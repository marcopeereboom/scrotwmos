/*
 * Copyright (c) 2026 Marco Peereboom <marco@peereboom.us>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * test_mon_mix -- the monitor's mixer (mon_mix.c) with no card: the
 * test plays a VMM on a socketpair.  A source's periods are taken on the
 * host's clock, a credit each, about one each 10 ms; yanked, the same.
 * A slot taken twice, or out of range, is refused.  A bad record, or a
 * period past the source's credits, ends the source: its socket closed.
 * mix_end closes it.  A container's FIFO: drained as its writer writes,
 * never holding it; its microphone's made beside it, its session's own;
 * mix_end lets it go.  The microphone: on for a source alone, off as that
 * source ends.  check-sound plays and records a card.
 */

#include "lib/libsession/mon_mix.h"
#include "vmm/snd_wire.h"
#include "tally.h"

#include <sys/socket.h>

#include <sys/stat.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static struct snd_play	rec;

/* A period to the mixer: 0, or -1. */
static int
play(int s)
{
	rec.op = SND_PLAY;
	rec.frames = SND_PERIOD_FRAMES;
	return (write(s, &rec, sizeof(rec)) == (ssize_t)sizeof(rec) ? 0 : -1);
}

/* The credits back in ms: their count. */
static int
credits(int s, int ms)
{
	struct snd_credit	c;
	struct pollfd		p;
	int64_t			end = now_ms() + ms;
	int			n = 0;

	p.fd = s;
	p.events = POLLIN;
	while (now_ms() < end && poll(&p, 1, (int)(end - now_ms())) == 1) {
		if (read(s, &c, sizeof(c)) != (ssize_t)sizeof(c) ||
		    c.op != SND_CREDIT)
			break;
		n += (int)c.n;
	}
	return (n);
}

/* The mixer's end closed in ms, past the credits before it: 1, or 0. */
static int
hung_up(int s, int ms)
{
	struct pollfd	p;
	char		b[sizeof(struct snd_credit)];
	int64_t		end = now_ms() + ms;
	ssize_t		n;

	p.fd = s;
	p.events = POLLIN;
	while (now_ms() < end && poll(&p, 1, (int)(end - now_ms())) == 1)
		if ((n = read(s, b, sizeof(b))) <= 0)
			return (n == 0);
	return (0);
}

int
main(void)
{
	int	sv[2], tv[2], k, ok;
	int64_t	t0;

	tally_plan(19);
	printf("--- test_mon_mix ---\n");
	if (mix_start("/nonexistent") != 0)
		errx(1, "no mixer");
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0 ||
	    socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, tv) != 0)
		err(1, "socketpair");
	tally_check(mix_add(3, sv[0]) == 0 && mix_get(3) == 1,
	    "a source added, on");
	tally_check(mix_add(3, tv[0]) == -1 && mix_add(MIX_SRC_MAX, tv[0]) ==
	    -1 && mix_add(-1, tv[0]) == -1 && mix_get(4) == -1,
	    "a slot taken, past the end or below: refused; none: -1");

	t0 = now_ms();
	for (k = 0, ok = 1; k < SND_WINDOW; k++)
		ok = ok && play(sv[1]) == 0;
	tally_check(ok && credits(sv[1], 2000) == SND_WINDOW,
	    "no card: the window's periods taken, a credit each");
	tally_check(now_ms() - t0 >= 25,
	    "on the host's clock, not at once");
	for (k = 0, ok = 1; k < 20; k++)
		ok = ok && play(sv[1]) == 0 && credits(sv[1], 200) == 1;
	tally_check(ok && now_ms() - t0 >= 200,
	    "20 periods more, 10 ms each");

	mix_set(3, 0);
	tally_check(mix_get(3) == 0 && play(sv[1]) == 0 &&
	    credits(sv[1], 200) == 1, "yanked: taken and dropped, a credit");
	mix_set(3, 1);

	/* One taken at once on the clock; two past the window overflow. */
	for (k = 0, ok = 1; k < SND_WINDOW + 2; k++)
		ok = ok && play(sv[1]) == 0;
	tally_check(ok && hung_up(sv[1], 2000) && mix_get(3) == -1,
	    "a period past the credits: the source ended");

	tally_check(mix_add(3, tv[0]) == 0 && write(tv[1], "x", 1) == 1 &&
	    hung_up(tv[1], 2000) && mix_get(3) == -1,
	    "a bad record: the source ended");

	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0)
		err(1, "socketpair");
	mix_add(5, sv[0]);
	tally_check(mix_mic(7) == -1 && mix_mic_get() == -1,
	    "the microphone refused for a slot with no source");
	tally_check(mix_mic(5) == 0 && mix_mic_get() == 5,
	    "the microphone on for a source");
	mix_end(5);
	tally_check(mix_get(5) == -1 && hung_up(sv[1], 2000),
	    "mix_end: the source closed");
	tally_check(mix_mic_get() == -1,
	    "the microphone off as its source ends");
	tally_check(mix_mic(-1) == 0 && mix_mic_get() == -1,
	    "the microphone off");

	/* A container's FIFO: its writer's bytes drained on the clock. */
	{
		char		 dir[] = "/tmp/test_mon_mix.XXXXXX", p[64], m[64];
		struct stat	 st;
		static uint8_t	 pcm[SND_PERIOD_BYTES * 50];
		int		 rfd, w;
		ssize_t		 n;
		size_t		 off = 0;

		if (mkdtemp(dir) == NULL)
			err(1, "mkdtemp");
		(void)snprintf(p, sizeof(p), "%s/sound", dir);
		(void)snprintf(m, sizeof(m), "%s/mic", dir);
		if ((rfd = open("/dev/null", O_RDONLY)) < 0)
			err(1, "/dev/null");
		tally_check(mix_add_stream(6, rfd, -1, -1) == -1 &&
		    mix_add_fifo(6, p, m, getuid(), getgid()) == 0 &&
		    mix_get(6) == 1,
		    "a stream source needs its write end; a FIFO made, on");
		tally_check(lstat(m, &st) == 0 && S_ISFIFO(st.st_mode) &&
		    (st.st_mode & 07777) == 0600 && st.st_uid == getuid(),
		    "its microphone's FIFO made, 0600, its session's");
		tally_check(mix_mic(6) == 0 && mix_mic_get() == 6,
		    "the microphone on for a container");
		(void)close(rfd);
		if ((w = open(p, O_WRONLY)) < 0)
			err(1, "%s", p);
		t0 = now_ms();
		/* Half a second of frames, past the FIFO's 64 KiB. */
		while (off < sizeof(pcm) && now_ms() - t0 < 5000) {
			if ((n = write(w, pcm + off, sizeof(pcm) - off)) > 0)
				off += (size_t)n;
		}
		tally_check(off == sizeof(pcm),
		    "its writer never held: half a second of bytes taken, past "
		    "the FIFO's room");
		(void)close(w);
		mix_end(6);
		/* The thread's poll lets the FIFO go as it wakes. */
		t0 = now_ms();
		while ((w = open(p, O_WRONLY | O_NONBLOCK)) >= 0 &&
		    now_ms() - t0 < 1000) {
			(void)close(w);
			(void)usleep(10000);
		}
		tally_check(mix_get(6) == -1 && w == -1 && errno == ENXIO,
		    "mix_end: the FIFO has no reader");
		tally_check(mix_mic_get() == -1,
		    "the microphone off as the container ends");
		(void)unlink(p);
		(void)unlink(m);
		(void)rmdir(dir);
	}
	return (tally_done());
}
