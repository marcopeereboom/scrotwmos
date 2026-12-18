/*
 * Copyright (c) 2026 Marco Peereboom <marco@scrotwmos.org>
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
 * test_bus_chan -- a session's control channel's pump (lib/libbus/
 * bus_chan.c): two ends, each a socket pair's, joined by a fake bus that
 * hands each message to the other end; the bytes cross whole and in
 * order, the window holds, a full bus holds a chunk and sends it after,
 * a peer that lies is refused, and the end comes when both sides are
 * done.
 */

#include "lib/libbus/bus_chan.h"
#include "lib/libbus/bus_msg.h"
#include "tally.h"

#include <sys/socket.h>

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PLAN	9

/* The fake bus: messages one end sent, in order, and whether it is full. */
struct fake {
	struct bus_msg	 q[512];
	int		 n;
	int		 full;
};

static int
fake_send(void *arg, const struct bus_msg *msg)
{
	struct fake	*f = arg;

	if (f->full)
		return (1);
	if (f->n == (int)(sizeof(f->q) / sizeof(f->q[0])))
		return (-1);
	f->q[f->n++] = *msg;
	return (0);
}

/* Each message f holds, given to c, as the other end's bus would. */
static int
deliver(struct fake *f, struct bus_chan *c)
{
	int	i, rv = 0;

	for (i = 0; i < f->n && rv == 0; i++)
		rv = bus_chan_recv(c, &f->q[i]);
	f->n = 0;
	return (rv);
}

static void
pair(int sv[2])
{
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv) != 0) {
		perror("socketpair");
		exit(1);
	}
}

int
main(void)
{
	static struct bus_chan	a, b;
	static struct fake	fa, fb;
	static uint8_t		big[200 * 1024], got[sizeof(big)];
	struct bus_msg		m;
	size_t			off = 0, have = 0;
	ssize_t			n;
	int			sa[2], sb[2], i, turns, ra, rb;

	tally_plan(PLAN);
	for (i = 0; i < (int)sizeof(big); i++)
		big[i] = (uint8_t)(i * 7 + 3);
	/* a's client writes on sa[0]; b's server end reads on sb[0]. */
	pair(sa);
	pair(sb);
	bus_chan_init(&a, 1, sa[1]);
	bus_chan_init(&b, 1, sb[1]);

	tally_check(bus_chan_wants(&a) == BUS_CHAN_READ,
	    "a new channel waits to read, nothing to write");

	/* 200 KiB from a's client to b's, through windows of 64 KiB. */
	for (turns = 0; turns < 10000 && have < sizeof(big); turns++) {
		if (off < sizeof(big) && (n = write(sa[0], big + off,
		    sizeof(big) - off)) > 0)
			off += (size_t)n;
		(void)bus_chan_pump(&a, fake_send, &fa);
		if (a.unacked > BUS_SPAWN_WINDOW) {
			tally_fail("past the window: %llu unacked",
			    (unsigned long long)a.unacked);
			break;
		}
		if (deliver(&fa, &b) != 0)
			break;
		(void)bus_chan_pump(&b, fake_send, &fb);
		if (deliver(&fb, &a) != 0)
			break;
		while ((n = read(sb[0], got + have, sizeof(got) - have)) > 0)
			have += (size_t)n;
	}
	tally_check(have == sizeof(big) && memcmp(big, got, have) == 0,
	    "200 KiB cross whole and in order, the window held (%zu of "
	    "%zu)", have, sizeof(big));
	tally_check(a.unacked == 0 && b.out_len == 0,
	    "every byte taken: nothing in flight after");

	/* A full bus: the chunk read is held, and sent first after. */
	(void)write(sa[0], "held", 4);
	fa.full = 1;
	(void)bus_chan_pump(&a, fake_send, &fa);
	tally_check(a.has_held && fa.n == 0 &&
	    !(bus_chan_wants(&a) & BUS_CHAN_READ),
	    "a full bus: the chunk held, no more read");
	fa.full = 0;
	(void)bus_chan_pump(&a, fake_send, &fa);
	tally_check(!a.has_held && fa.n == 1 &&
	    fa.q[0].u.ctl_chan_data.n == 4 &&
	    memcmp(fa.q[0].u.ctl_chan_data.data, "held", 4) == 0,
	    "room again: the held chunk sent first");
	(void)deliver(&fa, &b);
	(void)bus_chan_pump(&b, fake_send, &fb);
	(void)deliver(&fb, &a);
	while (read(sb[0], got, sizeof(got)) > 0)
		;

	/* A peer that lies: more than its window, or taken unsent. */
	memset(&m, 0, sizeof(m));
	m.hdr.type = BUS_MSG_CTL_CHAN_DATA;
	m.u.ctl_chan_data.id = 1;
	m.u.ctl_chan_data.n = BUS_SPAWN_CHUNK;
	for (i = 0, ra = 0; ra == 0 && i <= BUS_SPAWN_WINDOW /
	    BUS_SPAWN_CHUNK; i++)
		ra = bus_chan_recv(&b, &m);
	memset(&m, 0, sizeof(m));
	m.hdr.type = BUS_MSG_CTL_CHAN_TAKEN;
	m.u.ctl_chan_taken.id = 1;
	m.u.ctl_chan_taken.n = a.unacked + 1;
	rb = bus_chan_recv(&a, &m);
	tally_check(ra == -1 && rb == -1,
	    "past the window, or more taken than sent: refused");
	b.out_len = 0;

	/* The peer's CLOSE: its bytes written first, then the end. */
	memset(&m, 0, sizeof(m));
	m.hdr.type = BUS_MSG_CTL_CHAN_DATA;
	m.u.ctl_chan_data.id = 1;
	m.u.ctl_chan_data.n = 3;
	memcpy(m.u.ctl_chan_data.data, "bye", 3);
	(void)bus_chan_recv(&b, &m);
	bus_chan_msg(&m, 1, 0);
	rb = bus_chan_recv(&b, &m);
	n = read(sb[0], got, sizeof(got));
	tally_check(rb == 1 && n == 3 && memcmp(got, "bye", 3) == 0 &&
	    bus_chan_msg_id(&m) == 1 && m.hdr.type == BUS_MSG_CTL_CHAN_CLOSE,
	    "the peer's CLOSE: its last bytes written, the channel ends");

	/*
	 * Its client gone with bytes not yet taken: the end at once, no
	 * wait for TAKEN that may never come.
	 */
	(void)write(sa[0], "late", 4);
	(void)bus_chan_pump(&a, fake_send, &fa);
	fa.n = 0;
	tally_check(a.unacked == 4, "4 bytes sent, none taken");

	close(sa[0]);
	ra = bus_chan_pump(&a, fake_send, &fa);
	tally_check(ra == -1 && a.eof && a.unacked == 4,
	    "its client gone, 4 bytes not taken: the channel ends at once");
	close(sa[1]);
	close(sb[0]);
	close(sb[1]);
	return (tally_done());
}
