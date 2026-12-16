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
 * the monitor's end of its sound socket (vmm/snd_wire.h), up to
 * MIX_SRC_MAX, by the session's slot.  The mixer adds the periods of
 * every source that is on, clips the sum, and writes it to the onboard
 * card's PCM with the kernel's own ioctls.  It gives each source one
 * credit for each period it takes.
 *
 * A source that is off (yanked) has its periods taken and dropped on the
 * host's clock: no sample of it plays.  With no card, or the output off,
 * every source is taken that way.  The PCM opens as the first source is
 * added, plays silence while no source plays, and closes as the last
 * one ends: a codec's wake takes too long to wait for a period.  An
 * underrun is PREPARE
 * and on; a card gone is closed, said in the log, and taken as none.
 *
 * A source that sends a bad record, or more than its credits, is ended.
 * The mixer is a thread of the monitor's own: the monitor's loop can
 * wait seconds (an unlock's bcrypt, a disk's answer), and the card's
 * buffer is 40 ms.  The thread never blocks and never allocates.
 */

#define MIX_SRC_MAX	256		/* MONITOR_MAX_SESSIONS */

/*
 * The mixer's thread, the mixer empty, its card none, its nodes under
 * devdir (/dev): 0, or -1 said.  The calls below are the monitor loop's;
 * each takes the mixer's lock for a moment and wakes the thread.
 */
int	mix_start(const char *devdir);
/* Slot's source on fd, on: 0, or -1 (a slot taken, or out of range). */
int	mix_add(int slot, int fd);
/* Slot's source closed and gone. */
void	mix_end(int slot);
/* Slot's source on (1) or yanked (0). */
void	mix_set(int slot, int on);
/* Slot's source: 1 on, 0 yanked, -1 none. */
int	mix_get(int slot);
/* The card the mix plays on, N, or -1 for none (the output off). */
void	mix_card(int card);

#endif
