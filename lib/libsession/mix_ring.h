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

#ifndef _SESSION_MIX_RING_H_
#define _SESSION_MIX_RING_H_

/*
 * mix_ring -- a container's sound stream in the mixer: its writer's
 * bytes, as they come, in a ring of frames, and the card's periods out
 * of it.  The writer runs on its own clock (a container's PipeWire), the
 * card on its crystal; they drift apart.
 *
 * The ring holds MIX_RING_FRAMES, 120 ms, for a writer's bursts
 * (PipeWire's quantum, 1024 frames, is more than two periods).  It plays
 * once it holds MIX_RING_PRIME, or MIX_RING_WAIT_NS after its first
 * frame, the time a writer takes for a prime: a sound shorter than a
 * prime plays as soon as any other.  It plays to its last frame, the
 * rest of that period silence, and stops.
 *
 * A period it gives slips one frame for the drift: while the
 * mean of what it holds after a period is over MIX_RING_HIGH, the frame
 * past the period is skipped; under MIX_RING_LOW, the last frame is said
 * twice.  One frame a period is 2083 ppm, far over any crystal's drift;
 * a slipped frame is not heard.  The band between holds a burst's swing.
 * Past MIX_RING_TOP (a stall's backlog) it drops back to MIX_RING_PRIME
 * at once, not a frame a period.
 *
 * It counts what a listener can hear go wrong, for the mixer to say: the
 * periods lost, and the gaps, when it plays again within MIX_RING_GAP_NS
 * of its stop.
 */

#include <stddef.h>
#include <stdint.h>

#include "vmm/snd_wire.h"

#define MIX_RING_FRAMES	(12 * SND_PERIOD_FRAMES)
#define MIX_RING_LOW	(3 * SND_PERIOD_FRAMES)
#define MIX_RING_PRIME	(5 * SND_PERIOD_FRAMES)
#define MIX_RING_HIGH	(5 * SND_PERIOD_FRAMES)
#define MIX_RING_TOP	(9 * SND_PERIOD_FRAMES)
#define MIX_RING_WAIT_NS (MIX_RING_PRIME / SND_PERIOD_FRAMES * SND_PERIOD_NS)
#define MIX_RING_GAP_NS	(4 * MIX_RING_WAIT_NS)

struct mix_ring {
	uint32_t	first;		/* the oldest frame */
	uint32_t	held;		/* whole frames from first */
	uint32_t	part;		/* bytes of a frame not whole yet */
	uint32_t	mean;		/* held after a period, a mean, x 16 */
	int		primed;		/* it plays */
	uint32_t	lost;		/* periods dropped */
	uint32_t	gaps;
	uint64_t	now;		/* the last period due */
	uint64_t	since;		/* its first frame seen, 0 not yet */
	uint64_t	stopped;	/* 0: not since it was reset */
	int16_t		f[MIX_RING_FRAMES * SND_CHANNELS];
};

/* r empty, not playing. */
void		mix_ring_reset(struct mix_ring *r);
/*
 * Where the writer's next bytes go: *at, and the room there, in one run
 * (the ring's end cuts it); 0 when full.  Full, a writer's new bytes go
 * in after mix_ring_drop, which drops the oldest period.
 */
size_t		mix_ring_room(struct mix_ring *r, uint8_t **at);
/* n bytes written at the room's start. */
void		mix_ring_put(struct mix_ring *r, size_t n);
/* n bytes of b in, at most the room. */
void		mix_ring_fill(struct mix_ring *r, const uint8_t *b, size_t n);
/*
 * The card's period is due at now (ns, not 0): 1 when the ring gives
 * one; 0 when it does not play.
 */
int		mix_ring_due(struct mix_ring *r, uint64_t now);
/*
 * The next period into out, a frame slipped for the drift, and those
 * frames taken; after its last frame, silence.  Only when it is due.
 */
void		mix_ring_period(struct mix_ring *r, int16_t *out);
/* A full ring's oldest period dropped. */
void		mix_ring_drop(struct mix_ring *r);

#endif /* _SESSION_MIX_RING_H_ */
