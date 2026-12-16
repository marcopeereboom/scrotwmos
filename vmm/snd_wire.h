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
 * snd_wire -- a session VM's sound socket, swm-vmm to the monitor's
 * mixer.  The monitor gives the VMM its end with HOT_SOUND on the
 * hot-plug slot's socket (hot_wire.h).  It is a SOCK_SEQPACKET; neither
 * end takes a descriptor on it.
 *
 * The VMM sends SND_PLAY records: one period of the guest's playback,
 * SND_PERIOD_FRAMES frames of S16_LE 48 kHz stereo.  It sends one only
 * on a credit.  It holds SND_WINDOW credits when it gets the socket.
 * The monitor sends one SND_CREDIT for each period it takes: on the
 * card's clock when the session's sound is on, on its own timer when
 * it is yanked.  So the guest's buffers complete at the rate the card
 * plays.  The VMM's hang-up, or the monitor's, ends the stream; the VMM
 * then plays to nothing on its own timer.
 *
 * The monitor sends SND_REC records, the shape of SND_PLAY's, only while
 * the microphone is on for the session: one period of the card's
 * capture each, at the card's pace, no credit.  The VMM fills the
 * guest's capture on its own timer from them, with silence when none is
 * there, and drops the oldest past SND_REC_HELD.
 */

#ifndef VMM_SND_WIRE_H
#define VMM_SND_WIRE_H

#include <stdint.h>

#define SND_RATE		48000
#define SND_CHANNELS		2
#define SND_FRAME_BYTES		(SND_CHANNELS * 2)	/* S16_LE */
#define SND_PERIOD_FRAMES	480			/* 10 ms */
#define SND_PERIOD_BYTES	(SND_PERIOD_FRAMES * SND_FRAME_BYTES)
#define SND_PERIOD_NS		(1000000000ULL * SND_PERIOD_FRAMES / SND_RATE)
#define SND_WINDOW		4			/* periods in flight */
#define SND_REC_HELD		8			/* capture periods held */

#define SND_PLAY	1	/* VMM -> monitor: one period */
#define SND_CREDIT	2	/* monitor -> VMM: one period taken */
#define SND_REC		3	/* monitor -> VMM: one period, the microphone */

/* SND_PLAY, and SND_REC. */
struct snd_play {
	uint32_t	op;
	uint32_t	frames;		/* SND_PERIOD_FRAMES */
	uint8_t		pcm[SND_PERIOD_BYTES];
};

struct snd_credit {
	uint32_t	op;
	uint32_t	n;		/* periods, 1 to SND_WINDOW */
};

#endif /* VMM_SND_WIRE_H */
