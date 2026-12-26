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

#include <sys/param.h>

#include "link.h"

#define SLACK_US	20000		/* the queue a link may have */
#define RATE_US		200000		/* a rate's life, and two trips */
#define LARGE		65536		/* bytes enough to time a link */
#define TRIP_US		10000000	/* a round trip sample's life */

void
link_reset(struct link *l)
{
	l->acked = l->change = l->seq;
	l->out_bytes = l->done_bytes = 0;
	l->rate = l->trip = 0;
}

/* Whether a paint is late: more frames would only grow old in a queue. */
static bool
stalled(const struct link *l, uint64_t now)
{
	return (l->seq != l->acked &&
	    now - l->sent[(l->acked + 1) % MAX_OUT].us >
	    2 * l->trip + STALL_US);
}

/* Whether more bytes and more frames fit, before those that wait. */
static bool
fits(const struct link *l, uint64_t bytes, uint32_t frames)
{
	uint64_t	w;

	w = l->rate * (l->trip + l->trip / 4 + SLACK_US) / 1000000;
	return (l->seq - l->acked + frames < MAX_OUT &&
	    l->out_bytes + bytes < MAX(w, MIN_WINDOW));
}

/* Both as large as the last. */
bool
link_wide(const struct link *l, uint64_t now)
{
	return (!stalled(l, now) &&
	    fits(l, 2 * l->sent[l->seq % MAX_OUT].bytes, 1));
}

bool
link_open(struct link *l, uint64_t now)
{
	if (stalled(l, now))
		return (false);
	if (l->seq == l->acked || fits(l, 0, 0))
		return (true);
	/* The link was the limit: the frames out measure it. */
	l->sent[l->seq % MAX_OUT].full = true;
	return (false);
}

void
link_sent(struct link *l, uint64_t now, uint64_t bytes, bool refresh)
{
	struct sent	*s = &l->sent[++l->seq % MAX_OUT];

	if (!refresh)
		l->change = l->seq;
	s->us = now;
	if (l->out_bytes == 0)
		l->done_us = now;	/* it was idle: no time was lost */
	s->bytes = bytes;
	s->done = l->done_bytes;
	s->done_us = l->done_us;
	s->full = false;
	s->alone = l->out_bytes == 0;
	l->out_bytes += bytes;
}

/*
 * The round trip is the least seen; only a small frame alone on the link
 * may raise it, for no queue is in it.  The rate is the most seen of
 * late.  A large frame alone on the link gives it less the round trip,
 * but at least half a trip: the difference of two close times is noise.
 * Any other gives what was painted since its send, only a lower bound
 * unless the window was full.
 */
bool
link_painted(struct link *l, uint64_t now, uint32_t n)
{
	struct sent	*s = &l->sent[n % MAX_OUT];
	uint64_t	 r, t;
	bool		 large;

	if (n == l->acked || n - l->acked > l->seq - l->acked)
		return (false);
	while (l->acked != n) {
		l->acked++;
		l->out_bytes -= l->sent[l->acked % MAX_OUT].bytes;
		l->done_bytes += l->sent[l->acked % MAX_OUT].bytes;
		if (l->acked == l->change)
			l->still_us = now;
	}
	l->done_us = now;
	t = MAX(now - s->us, 1);
	if (l->trip == 0 || t <= l->trip || (s->alone &&
	    s->bytes <= MIN_WINDOW && now - l->trip_us > TRIP_US)) {
		l->trip = t;
		l->trip_us = now;
	}
	r = (l->done_bytes - s->done) * 1000000 / MAX(now - s->done_us, 1);
	large = s->alone && s->bytes >= LARGE;
	if (large)
		r = MAX(r, s->bytes * 1000000 /
		    MAX(t - l->trip, l->trip / 2 + 1));
	if (r >= l->rate || ((s->full || large) &&
	    now - l->rate_us > RATE_US + 2 * l->trip)) {
		l->rate = r;
		l->rate_us = now;
	}
	return (true);
}

uint64_t
link_quiet(const struct link *l, uint64_t now)
{
	return ((int32_t)(l->acked - l->change) >= 0 ? now - l->still_us : 0);
}

void
link_wait(struct link *l, uint64_t now)
{
	l->still_us = now;
}

uint64_t
link_us(const struct link *l, uint64_t bytes)
{
	return (l->rate == 0 ? 0 : bytes * 1000000 / l->rate);
}
