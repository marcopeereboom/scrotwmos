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
 * mix_end closes it.  check-sound plays a card.
 */

#include "lib/libsession/mon_mix.h"
#include "vmm/snd_wire.h"
#include "tally.h"

#include <sys/socket.h>

#include <err.h>
#include <poll.h>
#include <stdio.h>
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

	tally_plan(9);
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
	mix_end(5);
	tally_check(mix_get(5) == -1 && hung_up(sv[1], 2000),
	    "mix_end: the source closed");
	return (tally_done());
}
