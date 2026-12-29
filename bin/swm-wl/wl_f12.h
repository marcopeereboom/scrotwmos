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
 * wl_f12.h -- F12 settings' rows and keys, with no compositor in them:
 * wl_panel.c draws them and takes the keys.
 *
 * The body: a failed save's line and a blank first, when there is one;
 * then POINTER and its six rows, a blank, KEYBOARD and its two, a blank,
 * TIME and its one, a blank, SOUND and its four, then a row for each
 * running session with sound (struct f12_snd), on or off, then the
 * microphone's: off, or on for one of them.  + and - step the selected
 * row; - on a session's row yanks its sound, + gives it back; on the
 * microphone's they step through the sessions, then off.  Enter on the
 * time zone's asks for its name in a popup (f12_zone_box).  Left/Right
 * are the keys line's (wl_fscreen.h).  The volume keys step the volume
 * and the mute from any screen (f12_sound_key).
 */

#ifndef SWM_WL_F12_H
#define SWM_WL_F12_H

#include "bin/swm-wl/wl_fscreen.h"
#include "lib/libkeys/keys.h"		/* struct keys_settings */

#include <stdbool.h>
#include <stddef.h>

#define F12_SPEED	0
#define F12_PROFILE	1
#define F12_NATURAL	2
#define F12_TAP		3
#define F12_LEFT	4
#define F12_CURSOR	5
#define F12_DELAY	6
#define F12_RATE	7
#define F12_ZONE	8
#define F12_OUTPUT	9
#define F12_VOLUME	10
#define F12_MUTE	11
#define F12_MIC_VOLUME	12
#define F12_ROWS	13
/* The keys line, the failed save and its blank, four headers, three blanks. */
#define F12_LINES	(1 + 2 + 4 + 3 + F12_ROWS)
#define F12_SND_MAX	16	/* session rows; HELPER_SOUND_ROWS */
#define F12_SND_NAME	64	/* SESSION_NAME_MAX */

/*
 * The running sessions with sound, as the monitor said, each on or off,
 * and the one the microphone is on for: mic 1 + its index, 0 off.  out is
 * the output as it is (HELPER_SOUND_OUT_*), the output's row's value.
 * tone: the last key asked for the test tone, so a failure is its, not a
 * save's.
 */
struct f12_snd {
	unsigned int	out;
	bool	tone;
	int	n;
	char	name[F12_SND_MAX][F12_SND_NAME];
	bool	on[F12_SND_MAX];
	int	mic;
};
#define F12_VOLUME_STEP	5	/* percent */

/* F12's own keys: + and - on a row that steps, Enter on the time zone's. */
#define F12_S_STEP	PANEL_S_OWN(0)
#define F12_S_ZONE	PANEL_S_OWN(1)
extern const struct panel_keys	f12_keys;
/* F12's state with row sel selected, its PANEL_*. */
int	f12_state(int sel);

/*
 * Line idx of F12 into raw ("" for none): s the values in force, sel the
 * row selected, msg a failed save's reason or "" for none.  Line 0 is the
 * keys line's, not F12's.
 */
void	f12_line(char *raw, size_t len, int idx, const struct keys_settings *s,
	    const char *msg, const struct f12_snd *snd);
/* F12's lines and rows with snd's sessions and the microphone's. */
int	f12_lines(const struct f12_snd *snd);
int	f12_rows(const struct f12_snd *snd);
/* The microphone's row with snd's sessions. */
int	f12_mic_row(const struct f12_snd *snd);
/* Row sel's line, f12_line's: the one drawn inverse. */
int	f12_sel_line(int sel, bool msg);
/*
 * Row's value in s one step on, dir 1 (+) or -1 (-), in its range: an
 * on/off row on or off, acceleration adaptive or flat.
 */
void	f12_step(struct keys_settings *s, int row, int dir);

/* What f12_change did with a key. */
#define F12_NONE	0	/* not + or - (=, keypad): nothing */
#define F12_CHANGED	1	/* s stepped, to be saved */
#define F12_REFUSED	2	/* + or -, but not a real key on an F12 a
				 * real keyboard opened and drew */
#define F12_SESSION	3	/* a session's row turned: snd's, to send */
#define F12_MIC		4	/* the microphone's row turned: snd's mic */
#define F12_TONE	5	/* the test tone asked for, on any row */
#define F12_ASK		6	/* the time zone's name to be asked for */

/*
 * Key sym on row of s: + (or =, keypad +) steps it up, - (keypad -)
 * down (f12_step), t asks for the test tone, Enter on the time zone's
 * row for its name, + and - nothing there, only when panel_may_act
 * lets key on an F12 opened by a real keyboard (real) and drawn.
 */
int	f12_change(struct keys_settings *s, struct f12_snd *snd, int row,
	    xkb_keysym_t sym, enum key_trust key, bool real, bool drawn);

/*
 * The time zone's popup, typed so far in its field: the zones typed is
 * part of (zone_match), F12_FOUND at most and how many there are.
 */
#define F12_FOUND	6
struct f12_pop {
	char			found[KEYS_ZONE_LEN + sizeof("Found: ")];
	char			name[F12_FOUND][KEYS_ZONE_LEN + 2];
	char			field[KEYS_ZONE_LEN + sizeof("Name        _")];
	struct panel_popup	p;	/* its answer the caller's */
};
void	f12_zone_box(struct f12_pop *e, const char *typed);
/* The zone typed names, whole or the only one it is part of, or NULL. */
const char	*f12_zone_pick(const char *typed);

/* Why s lets no test tone be heard, or NULL. */
const char	*f12_tone_why(const struct keys_settings *s);

/*
 * A volume key sym (XF86AudioRaiseVolume, XF86AudioLowerVolume,
 * XF86AudioMute) on s: up and down step the volume and unmute, mute
 * turns the mute over.  F12_NONE for any other key, F12_CHANGED when s
 * changed, F12_REFUSED for a volume key with the sound off: it does
 * nothing.
 */
int	f12_sound_key(struct keys_settings *s, xkb_keysym_t sym);

/*
 * The mic key, with the microphone as snd says: F12_MIC and in name the
 * session to turn it on for (focus, the focused workspace's), or "" to
 * turn it off.  F12_REFUSED to turn it on under the lock (locked) or
 * with no focus.
 */
int	f12_mic_key(const struct f12_snd *snd, const char *focus,
	    bool locked, char *name, size_t len);

#endif
