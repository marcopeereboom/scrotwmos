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

#include "lib/libsession/mix_ring.h"

#include <string.h>

#define RING_BYTES	((size_t)MIX_RING_FRAMES * SND_FRAME_BYTES)

void
mix_ring_reset(struct mix_ring *r)
{
	r->first = r->held = r->part = r->mean = 0;
	r->primed = 0;
}

/* n frames taken from first. */
static void
take(struct mix_ring *r, uint32_t n)
{
	r->first = (r->first + n) % MIX_RING_FRAMES;
	r->held -= n;
}

size_t
mix_ring_room(struct mix_ring *r, uint8_t **at)
{
	size_t	off, room;

	off = (size_t)((r->first + r->held) % MIX_RING_FRAMES) *
	    SND_FRAME_BYTES + r->part;
	room = (size_t)(MIX_RING_FRAMES - r->held) * SND_FRAME_BYTES - r->part;
	if (room > RING_BYTES - off)
		room = RING_BYTES - off;
	*at = (uint8_t *)r->f + off;
	return (room);
}

void
mix_ring_fill(struct mix_ring *r, const uint8_t *b, size_t n)
{
	uint8_t	*at;
	size_t	 room;

	while (n > 0 && (room = mix_ring_room(r, &at)) > 0) {
		if (room > n)
			room = n;
		memcpy(at, b, room);
		mix_ring_put(r, room);
		b += room;
		n -= room;
	}
}

void
mix_ring_put(struct mix_ring *r, size_t n)
{
	r->part += (uint32_t)n;
	r->held += r->part / SND_FRAME_BYTES;
	r->part %= SND_FRAME_BYTES;
	if (!r->primed && r->held >= MIX_RING_PRIME) {
		r->primed = 1;
		r->mean = 16 * (r->held - SND_PERIOD_FRAMES);
	}
}

uint32_t
mix_ring_periods(const struct mix_ring *r)
{
	return (r->primed ? r->held / SND_PERIOD_FRAMES : 0);
}

uint32_t
mix_ring_due(struct mix_ring *r)
{
	if (r->primed && r->held < SND_PERIOD_FRAMES)
		r->primed = 0;
	return (mix_ring_periods(r));
}

void
mix_ring_period(struct mix_ring *r, int16_t *out)
{
	uint32_t	k, use = SND_PERIOD_FRAMES, at;

	/* Past the top (a stall's backlog): back to the mean at once. */
	if (r->held > MIX_RING_TOP) {
		while (r->held > MIX_RING_PRIME)
			take(r, SND_PERIOD_FRAMES);
		r->mean = 16 * (r->held - SND_PERIOD_FRAMES);
	}
	if (r->mean / 16 > MIX_RING_HIGH && r->held > SND_PERIOD_FRAMES)
		use++;		/* the frame past the period skipped */
	else if (r->mean / 16 < MIX_RING_LOW)
		use--;		/* the last frame said twice */
	for (k = 0; k < SND_PERIOD_FRAMES; k++) {
		at = (r->first + (k < use ? k : use - 1)) % MIX_RING_FRAMES;
		memcpy(out + (size_t)k * SND_CHANNELS,
		    r->f + (size_t)at * SND_CHANNELS, SND_FRAME_BYTES);
	}
	take(r, use);
	/* What is left, a mean; unsigned, the difference wraps back. */
	r->mean += r->held - r->mean / 16;
}

void
mix_ring_drop(struct mix_ring *r)
{
	take(r, SND_PERIOD_FRAMES);
}
