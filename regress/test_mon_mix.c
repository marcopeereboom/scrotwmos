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
 * one that writes without end is held to MIX_READS a period, on or
 * yanked; mix_end lets it go.  The microphone: on for a source alone,
 * off as that source ends.  check-sound plays and records a card.
 *
 * A stream's ring (mix_ring.c): it plays once primed and keeps its
 * writer's frames whole across its end and a byte at a time; a writer
 * faster or slower than the card by 2000 ppm plays on, a frame slipped
 * now and then, never a period lost or of silence; a full ring drops its
 * oldest period.  A sound shorter than the prime plays as soon as a
 * longer one, to its last frame, and leaves none for the next; a stop
 * short of 200 ms is counted as a gap.
 */

#include "lib/libsession/mix_ring.h"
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
static struct mix_ring	ring;
static uint32_t		next;		/* the ring writer's next frame */

/*
 * n frames of the ramp into the ring, by at most step bytes a write; a
 * full ring's oldest period dropped for them, as the mixer does.
 */
static void
ring_feed(uint32_t n, size_t step)
{
	int16_t		 f[SND_CHANNELS * 2048];
	const uint8_t	*b = (const uint8_t *)f;
	uint8_t		*at;
	size_t		 len = (size_t)n * SND_FRAME_BYTES, off = 0, room;
	uint32_t	 k;

	if (n > 2048) {
		ring_feed(2048, step);
		ring_feed(n - 2048, step);
		return;
	}
	for (k = 0; k < n; k++)
		f[2 * k] = f[2 * k + 1] = (int16_t)((next + k) % 30000);
	next += n;
	while (off < len) {
		if ((room = mix_ring_room(&ring, &at)) == 0) {
			mix_ring_drop(&ring);
			continue;
		}
		if (room > step)
			room = step;
		if (room > len - off)
			room = len - off;
		memcpy(at, b + off, room);
		mix_ring_put(&ring, room);
		off += room;
	}
}

/*
 * periods periods of a writer ppm off the card's clock, its frames
 * burst at a time (1 for each period, 1024 for PipeWire's quantum),
 * each frame of the ramp: 1 when each played period went on from the
 * last by a frame, a skipped one or a frame said again, and none
 * stopped once it played; *slips the slipped frames.
 */
static int
ring_drift(int ppm, uint32_t burst, int periods, int *slips)
{
	int16_t		out[SND_PERIOD_FRAMES * SND_CHANNELS];
	double		due;
	int32_t		last = -1, d;
	uint32_t	fed = 0, per, k;
	int		i, played = 0;

	mix_ring_reset(&ring);
	next = 0;
	*slips = 0;
	for (i = 0; i < periods; i++) {
		due = (i + 1) * SND_PERIOD_FRAMES * (1 + ppm * 1e-6) +
		    MIX_RING_PRIME;
		per = burst == 1 ? (uint32_t)due - fed : 0;
		while (burst > 1 && fed + per + burst <= due)
			per += burst;
		ring_feed(per, 1000);
		fed += per;
		if (!mix_ring_due(&ring, (uint64_t)(i + 1) * SND_PERIOD_NS)) {
			if (played)
				return (0);
			continue;	/* not primed yet */
		}
		played = 1;
		mix_ring_period(&ring, out);
		for (k = 0; k < SND_PERIOD_FRAMES; k++) {
			if (out[2 * k] != out[2 * k + 1])
				return (0);
			if (last >= 0) {
				d = (out[2 * k] - last + 30000) % 30000;
				if (d != 1)
					(*slips)++;
				if (d > 2)
					return (0);
			}
			last = out[2 * k];
		}
	}
	return (1);
}

/*
 * The bytes a FIFO's writer that never stops gets rid of in ms, the most
 * the mixer may take in that time in *most: a pipe's worth, and
 * MIX_READS reads of the ring's size at most for each period begun.
 */
static uint64_t
flood(int w, int ms, uint64_t *most)
{
	static uint8_t	b[65536];
	uint64_t	n = 0;
	int64_t		t0 = now_ms();
	ssize_t		r;

	while (now_ms() - t0 < ms)
		if ((r = write(w, b, sizeof(b))) > 0)
			n += (uint64_t)r;
	*most = sizeof(b) + (uint64_t)((now_ms() - t0) / 10 + 1) *
	    (2 * MIX_RING_FRAMES * SND_FRAME_BYTES +
	    (MIX_READS - 2) * SND_PERIOD_BYTES);
	return (n);
}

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

	tally_plan(32);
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
		{
			uint64_t	most, n1, n2;

			if (fcntl(w, F_SETFL, O_NONBLOCK) != 0)
				err(1, "O_NONBLOCK");
			n1 = flood(w, 300, &most);
			ok = n1 > SND_PERIOD_BYTES && n1 <= most;
			mix_set(6, 0);
			n2 = flood(w, 300, &most);
			tally_check(ok && n2 > SND_PERIOD_BYTES && n2 <= most,
			    "a writer without end held to a bound each "
			    "period, on or yanked");
			if (!ok || n2 > most)
				fprintf(stderr, "    took %llu, %llu of "
				    "%llu\n", (unsigned long long)n1,
				    (unsigned long long)n2,
				    (unsigned long long)most);
		}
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
	/* A stream's ring. */
	{
		int16_t		out[SND_PERIOD_FRAMES * SND_CHANNELS];
		uint8_t		*at;
		uint32_t	j;
		uint64_t	t = 1000000000ULL;
		int		slips;

		mix_ring_reset(&ring);
		next = 0;
		ring_feed(MIX_RING_PRIME - 1, SND_FRAME_BYTES * 2048);
		ok = !mix_ring_due(&ring, t);
		ring_feed(1, SND_FRAME_BYTES * 2048);
		tally_check(ok && mix_ring_due(&ring, t),
		    "a ring plays once primed");

		/* Two periods and 40 frames, none 0; nothing after them. */
		mix_ring_reset(&ring);
		next = 1;
		ring_feed(2 * SND_PERIOD_FRAMES + 40, SND_FRAME_BYTES * 2048);
		ok = !mix_ring_due(&ring, t) &&
		    !mix_ring_due(&ring, t + MIX_RING_WAIT_NS - 1);
		t += MIX_RING_WAIT_NS;
		tally_check(ok && mix_ring_due(&ring, t),
		    "a sound shorter than the prime plays in the prime's time");
		for (slips = 0; mix_ring_due(&ring, t) && slips < 10; slips++) {
			mix_ring_period(&ring, out);
			t += SND_PERIOD_NS;
		}
		for (j = 0; j < SND_PERIOD_FRAMES && out[2 * j] != 0; j++)
			;
		ok = slips == 3 && j >= 40 && j <= 42 &&
		    out[2 * j - 2] == 2 * SND_PERIOD_FRAMES + 40;
		for (; j < SND_PERIOD_FRAMES; j++)
			ok = ok && out[2 * j] == 0 && out[2 * j + 1] == 0;
		tally_check(ok && ring.held == 0 && !mix_ring_due(&ring, t),
		    "to its last frame, then silence, none kept for the next");
		tally_check(ring.gaps == 0 && ring.lost == 0,
		    "its end is no gap");
		ring_feed(MIX_RING_PRIME, SND_FRAME_BYTES * 2048);
		ok = mix_ring_due(&ring, t + MIX_RING_GAP_NS) &&
		    ring.gaps == 0;
		while (mix_ring_due(&ring, t))
			mix_ring_period(&ring, out);
		ring_feed(MIX_RING_PRIME, SND_FRAME_BYTES * 2048);
		tally_check(ok && mix_ring_due(&ring, t + MIX_RING_WAIT_NS) &&
		    ring.gaps == 1, "a gap counted when it plays again within "
		    "200 ms, not later");

		/* A byte at a time, its first period across the ring's end. */
		mix_ring_reset(&ring);
		ring.first = MIX_RING_FRAMES - 100;
		next = 1000;
		ring_feed(MIX_RING_PRIME + 7, 1);
		ok = mix_ring_due(&ring, t);
		mix_ring_period(&ring, out);
		for (j = 1; ok && j < SND_PERIOD_FRAMES - 1; j++)
			ok = out[2 * j] == (int16_t)(out[0] + j) &&
			    out[2 * j + 1] == out[2 * j];
		tally_check(ok, "its frames whole, a byte at a time, across "
		    "its end");

		tally_check(ring_drift(0, 1, 3000, &slips) && slips == 0,
		    "a writer on the card's clock: no slip");
		tally_check(ring_drift(2000, 1, 3000, &slips) && slips > 0 &&
		    ring.held <= MIX_RING_HIGH + 2 * SND_PERIOD_FRAMES,
		    "a writer 2000 ppm fast: a frame skipped now and then, no "
		    "period lost");
		tally_check(ring_drift(-2000, 1, 3000, &slips) && slips > 0,
		    "a writer 2000 ppm slow: a frame said twice now and then, "
		    "no period of silence");
		ok = ring_drift(1000, 1024, 20000, &slips) && slips > 0 &&
		    ring.held <= MIX_RING_TOP;
		tally_check(ok && ring_drift(-1000, 1024, 20000, &slips) &&
		    slips > 0, "PipeWire's quantum 1000 ppm fast or slow: "
		    "plays on, a frame slipped now and then");

		mix_ring_reset(&ring);
		next = 0;
		ring_feed(MIX_RING_FRAMES, SND_FRAME_BYTES * 2048);
		ok = mix_ring_room(&ring, &at) == 0 &&
		    ring.held == MIX_RING_FRAMES;
		ring_feed(1, SND_FRAME_BYTES * 2048);
		tally_check(ok && ring.first == SND_PERIOD_FRAMES &&
		    ring.lost == 1,
		    "a full ring: no room, its oldest period dropped only for "
		    "a new frame");
		mix_ring_period(&ring, out);
		tally_check(ring.held <= MIX_RING_PRIME - SND_PERIOD_FRAMES &&
		    out[0] == (int16_t)(next - ring.held - SND_PERIOD_FRAMES),
		    "past its top, a stall's backlog: back to the prime at "
		    "once, the newest kept");
	}
	return (tally_done());
}
