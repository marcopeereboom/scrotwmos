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
 * test_console_link -- the remote console's window (bin/swm-console/
 * link.c) on a link of the test's own, its clock too: it fills the link,
 * keeps its queue short, and stops for a page that does not paint.
 */

#include "tally.h"

#include <inttypes.h>
#include <string.h>

#include "../bin/swm-console/link.h"

#define MBIT		125000		/* bytes a second */
#define MS		1000

static struct link	l;
static uint64_t		now;

static void
fresh(void)
{
	memset(&l, 0, sizeof(l));
	now = 1000000000;
	link_reset(&l);
}

/* One frame alone: out at now, painted us later. */
static void
one(uint64_t bytes, uint64_t us)
{
	link_sent(&l, now, bytes, false);
	now += us;
	link_painted(&l, now, l.seq);
}

/*
 * A link of bps bytes a second and a round trip of trip, as many frames
 * of bytes as the window takes for us, then the rest painted: the bytes
 * painted in us, and the longest that a frame was out in *late.
 */
static uint64_t
run(uint64_t bps, uint64_t trip, uint64_t bytes, uint64_t us, uint64_t *late)
{
	static uint64_t	due[MAX_OUT], at[MAX_OUT];
	uint64_t	end = now + us, idle = now, sum = 0;
	uint32_t	n;

	*late = 0;
	for (; now < end || l.acked != l.seq; now += 100) {
		while (l.acked != l.seq && due[(l.acked + 1) % MAX_OUT] <= now) {
			n = l.acked + 1;
			*late = now - at[n % MAX_OUT] > *late ?
			    now - at[n % MAX_OUT] : *late;
			link_painted(&l, now, n);
			sum += now < end ? bytes : 0;
		}
		if (now >= end || !link_open(&l, now))
			continue;
		link_sent(&l, now, bytes, false);
		idle = (idle > now ? idle : now) + bytes * 1000000 / bps;
		at[l.seq % MAX_OUT] = now;
		due[l.seq % MAX_OUT] = idle + trip;
	}
	return (sum);
}

static void
test_links(void)
{
	static const struct {
		uint64_t	mbit, trip, bytes;
	} t[] = {
		{ 5, 100 * MS, 13000 }, { 20, 50 * MS, 30000 },
		{ 20, 50 * MS, 4000 }, { 100, 20 * MS, 80000 },
		{ 1000, 1 * MS, 40000 },
	};
	uint64_t	sum, late, whole, most;
	size_t		i;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		fresh();
		/* It learns the link first. */
		(void)run(t[i].mbit * MBIT, t[i].trip, t[i].bytes, 3000 * MS,
		    &late);
		sum = run(t[i].mbit * MBIT, t[i].trip, t[i].bytes, 3000 * MS,
		    &late);
		whole = t[i].mbit * MBIT * 3;
		tally_check(sum * 100 >= whole * 80,
		    "%" PRIu64 " Mbit/s, %" PRIu64 " ms: %" PRIu64
		    "%% of the link is used", t[i].mbit, t[i].trip / MS,
		    sum * 100 / whole);
		/* A trip and a quarter, the slack, and a frame, at the rate. */
		most = 2 * t[i].trip + 60 * MS +
		    2 * t[i].bytes * 1000000 / (t[i].mbit * MBIT);
		tally_check(late <= most, "%" PRIu64 " Mbit/s, %" PRIu64
		    " ms: the oldest frame is %" PRIu64 " ms old, %" PRIu64
		    " at most", t[i].mbit, t[i].trip / MS, late / MS,
		    most / MS);
	}
}

static void
test_rate(void)
{
	uint64_t	was, late;

	fresh();
	tally_check(link_us(&l, 1000000) == 0,
	    "a link that is not known needs no time");
	one(1000, 10 * MS);
	tally_check(l.trip == 10 * MS, "a small frame gives the round trip");

	/* The next takes the same time: the link's share is only noise. */
	one(300000, 10 * MS + 1);
	tally_check(l.rate <= 300000 / 5 * 1000,
	    "two close times give no wild rate: %" PRIu64 " MB/s",
	    l.rate / 1000000);

	/* The link gets slower: the estimate follows, in both ways. */
	was = l.rate;
	now += 1000 * MS;
	one(300000, 310 * MS);
	tally_check(l.rate < was / 10,
	    "a large frame alone brings the rate down: %" PRIu64 " kB/s",
	    l.rate / 1000);
	fresh();
	(void)run(100 * MBIT, 20 * MS, 30000, 2000 * MS, &late);
	was = l.rate;
	(void)run(5 * MBIT, 20 * MS, 30000, 5000 * MS, &late);
	tally_check(was > 80 * MBIT && l.rate < 10 * MBIT,
	    "a full window brings it down: %" PRIu64 " to %" PRIu64 " Mbit/s",
	    was / MBIT, l.rate / MBIT);
	tally_check(link_us(&l, l.rate) == 1000000,
	    "a second's bytes need a second");
}

static void
test_window(void)
{
	uint32_t	n;

	fresh();
	tally_check(link_open(&l, now), "a new page takes a frame");
	for (n = 0; n < 1000 && link_open(&l, now); n++)
		link_sent(&l, now, 1, false);
	tally_check(n == MAX_OUT, "at most %u frames are out", n);
	fresh();
	link_sent(&l, now, MIN_WINDOW, false);
	tally_check(!link_open(&l, now), "the least window is full");

	/* A page that paints nothing, on the best of links. */
	fresh();
	for (n = 0; n < 10; n++)
		one(100000, 1 * MS);
	for (n = 0; n < 1000 && link_open(&l, now); n++) {
		link_sent(&l, now, 1, false);
		now += 5 * MS;
	}
	tally_check(n <= STALL_US / (5 * MS) + 1,
	    "a page that does not paint gets %u frames in %d ms", n,
	    STALL_US / MS);
	now += 2 * STALL_US;
	tally_check(!link_open(&l, now) && !link_wide(&l, now),
	    "its window stays shut");
	link_painted(&l, now, l.seq);
	tally_check(link_open(&l, now), "a paint opens it");

	link_sent(&l, now, 1000, false);
	link_reset(&l);
	tally_check(link_open(&l, now) && l.out_bytes == 0 && l.rate == 0,
	    "the next page owes nothing");
}

static void
test_answers(void)
{
	uint32_t	was;

	/* The numbers go round. */
	fresh();
	l.seq = l.acked = l.change = UINT32_MAX - 1;
	link_sent(&l, now, 100, false);
	link_sent(&l, now, 100, false);
	link_sent(&l, now, 100, false);
	tally_check(l.seq == 1 && link_painted(&l, now + MS, 1) &&
	    l.out_bytes == 0 && l.acked == 1,
	    "an answer past the last number counts");
	tally_check(!link_painted(&l, now, 1), "the same answer again does not");
	was = l.acked;
	tally_check(!link_painted(&l, now, l.seq + 1) &&
	    !link_painted(&l, now, l.seq + 0x80000000) &&
	    !link_painted(&l, now, 0) && l.acked == was && l.out_bytes == 0,
	    "an answer for a frame never sent, or an old one, does not");
}

static void
test_quiet(void)
{
	fresh();
	link_sent(&l, now, 100, false);
	now += 5 * MS;
	tally_check(link_quiet(&l, now) == 0, "no quiet while a change is out");
	link_painted(&l, now, l.seq);
	now += 200 * MS;
	tally_check(link_quiet(&l, now) == 200 * MS,
	    "the quiet counts from the paint");
	link_sent(&l, now, 100, true);
	tally_check(link_quiet(&l, now) == 200 * MS,
	    "a refresh that goes out does not end it");
	now += 5 * MS;
	link_painted(&l, now, l.seq);
	tally_check(link_quiet(&l, now) == 205 * MS,
	    "nor does the refresh's paint");
	link_sent(&l, now, 100, false);
	tally_check(link_quiet(&l, now) == 0, "a change ends it");
	link_painted(&l, now, l.seq);
	now += 50 * MS;
	link_wait(&l, now);
	tally_check(link_quiet(&l, now + MS) == MS,
	    "link_wait counts from its time");
}

int
main(void)
{
	tally_plan(32);
	test_links();
	test_rate();
	test_window();
	test_answers();
	test_quiet();
	return (tally_done());
}
