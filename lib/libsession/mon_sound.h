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

#ifndef _SESSION_MON_SOUND_H_
#define _SESSION_MON_SOUND_H_

/*
 * mon_sound -- the onboard sound's card as the world's settings say
 * (F12): its master volume and mute, set through the card's control node
 * with the kernel's own ioctls (the monitor turns the sound itself on or
 * off first, device_sound_onboard).  No sound library and no server:
 * the monitor alone opens the node, root's 0600 as devtmpfs makes it.
 */

#include "lib/libkeys/keys.h"		/* struct keys_settings */

/*
 * s put to the card of the onboard function addr (NULL: none) under
 * sysroot (/sys) and devdir (/dev): the master's volume and mute, and the
 * capture's volume (the microphone's), when s has the sound on.  Each
 * failure said in the log, never a value; the box plays on as it was.
 * The card's number, the mixer's to play on, or -1 for none: no card, or
 * the sound off.  A card is waited for (up to 2 s) as addr is first
 * asked for, or asked for again after the sound was off; a later call
 * with still none does not wait.
 */
int	mon_sound_apply(const char *sysroot, const char *devdir,
	    const char *addr, const struct keys_settings *s);

/*
 * The card the last mon_sound_apply found none of, when its driver has
 * made it since (a DSP's firmware can take longer than the wait): set as
 * that call's settings say, its number; else -1, no wait.
 */
int	mon_sound_late(const char *sysroot, const char *devdir);

/*
 * The output after the last mon_sound_apply: HELPER_SOUND_OUT_OFF, NONE
 * or DEAD, or READY for a card, the mixer's to say more of (mix_out).
 */
int	mon_sound_out(void);

/*
 * The master on the control node fd: its volume at pct percent of the
 * control's range on every channel, its switch off when mute.  A card
 * with no master, a SoundWire one: its speaker's volume and switch.  0,
 * or -1 with errno (ENOENT: the card has neither).
 */
int	sound_master(int fd, int pct, int mute);

/*
 * The PCM device of card under devdir the mixer opens, for playback (dir
 * 'p') or capture ('c'): the one named "Speaker" or "Microphone", a
 * SoundWire card's, else the card's first of that stream, else 0.
 */
int	sound_pcm(const char *devdir, int card, char dir);

/*
 * The capture switch of card under devdir on (the microphone heard) or
 * off: 0, or -1 with errno (ENOENT: the card has none).  A SoundWire
 * card's is its microphone codec's (mon_sound.c's table), set to record
 * from its microphones first.  Its volume is the settings'
 * (mon_sound_apply).
 */
int	sound_capture(const char *devdir, int card, int on);

/*
 * The speaker amps of card under devdir on: each SoundWire amp whose
 * driver starts it muted (mon_sound.c's table), and of a pair one the
 * left, one the right.  0, a card with none too, or -1 with one still
 * off, said.  The volume and the mute stay the card's (sound_master).
 */
int	sound_amps(const char *devdir, int card);

#endif
