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

#ifndef _SESSION_MON_MIX_H_
#define _SESSION_MON_MIX_H_

/*
 * mon_mix -- the monitor's mixer.  Each session with sound is a source:
 * a VM's, the monitor's end of its sound socket (vmm/snd_wire.h); a
 * container's, its FIFO (mix_add_stream); up to
 * MIX_SRC_MAX, by the session's slot.  The mixer adds the periods of
 * every source that is on, clips the sum, and writes it to the onboard
 * card's PCM with the kernel's own ioctls, the speaker's amps on first
 * (sound_amps).  It gives each source one credit for each period it
 * takes.
 *
 * A source that is off (yanked) has its periods taken and dropped on the
 * host's clock: no sample of it plays.  With no card, or the output off,
 * every source is taken that way.  The PCM opens as the first source is
 * added, plays silence while no source plays, and closes as the last
 * one ends: a codec's wake takes too long to wait for a period.  An
 * underrun is PREPARE
 * and on; a card gone is closed, said in the log, and taken as none.
 *
 * The microphone is on for one source at most (mix_mic).  While it is,
 * and there is a card, the card's capture is open, and each period of it
 * goes to that source: a VM's as an SND_REC record, a container's into
 * its microphone FIFO.  With it off, the capture is closed and no source
 * gets a period: a VM records silence.  It goes off as its source ends.
 *
 * A source that sends a bad record, or more than its credits, is ended.
 * A container's FIFO has no credits: at most MIX_READS reads of it a
 * period, so one that writes without end is held to that, and costs the
 * other sources, the card and the monitor's calls below nothing they
 * hear.  What a listener can hear go wrong is logged, each source's at
 * most once in MIX_SAY_NS: periods lost, gaps, and a microphone whose
 * periods its session does not take.
 * The mixer is a thread of the monitor's own: the monitor's loop can
 * wait seconds (an unlock's bcrypt, a disk's answer), and the card's
 * buffer is 40 ms, up to 160 ms for a card with no 10 ms period.  The
 * thread never blocks and never allocates.
 */

#include <sys/types.h>

#define MIX_SRC_MAX	256		/* MONITOR_MAX_SESSIONS */
#define MIX_READS	16		/* each a period of bytes, or more */
#define MIX_SAY_NS	10000000000ULL

/*
 * The mixer's thread, the mixer empty, its card none, its nodes under
 * devdir (/dev): 0, or -1 said.  The calls below are the monitor loop's;
 * each takes the mixer's lock for a moment and wakes the thread.
 */
int	mix_start(const char *devdir);
/* Slot's source on fd, on: 0, or -1 (a slot taken, or out of range). */
int	mix_add(int slot, int fd);
/*
 * Slot's source a stream (a container's): fd the read end of its FIFO,
 * raw S16_LE 48 kHz stereo, its writer's own pace, no credits; wfd the
 * FIFO's write end, the mixer's to hold, so the FIFO never reads as
 * hung up while the container's writer is away; mfd its microphone
 * FIFO, open both ways for the same reason, or -1.  0, or -1.
 */
int	mix_add_stream(int slot, int fd, int wfd, int mfd);
/*
 * Slot's source a FIFO made at path, and its microphone's at mic, each
 * its session's own (uid, gid, 0600), any old one there removed first:
 * mix_add_stream on their ends.  0, or -1 with errno, nothing left made.
 */
int	mix_add_fifo(int slot, const char *path, const char *mic, uid_t uid,
	    gid_t gid);
/* Slot's source closed and gone. */
void	mix_end(int slot);
/* Slot's source on (1) or yanked (0). */
void	mix_set(int slot, int on);
/* Slot's source: 1 on, 0 yanked, -1 none. */
int	mix_get(int slot);
/*
 * The microphone on for slot's source, or off for -1; never saved.  0,
 * or -1 (no source at slot): the microphone as it was.
 */
int	mix_mic(int slot);
/* The slot the microphone is on for, or -1. */
int	mix_mic_get(void);
/* The card the mix plays on, N, or -1 for none (the output off). */
void	mix_card(int card);
/*
 * The test tone into the mix, half a second on the left then on the
 * right, from its start; a card or an amp that failed is tried again.
 * 0, or -1 with no card.
 */
int	mix_tone(void);
/*
 * The output as the mixer has it: HELPER_SOUND_OUT_NONE, REFUSED, GONE,
 * AMP, READY or PLAYING, a sample not zero in the last second.
 */
int	mix_out(void);

#endif
