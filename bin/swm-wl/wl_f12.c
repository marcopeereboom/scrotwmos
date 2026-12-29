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
 * wl_f12.c -- F12 settings' rows and keys (wl_f12.h).
 */

#include "bin/swm-wl/wl_f12.h"
#include "bin/swm-wl/wl_gate.h"	/* panel_may_act */
#include "lib/libcompat/zone.h"
#include "lib/libsession/helper.h"	/* HELPER_SOUND_OUT_* */

#include <stdio.h>
#include <string.h>

#define F12_DELAY_STEP	50	/* ms */
#define F12_RATE_STEP	5	/* keys per second */

static const uint16_t	f12_cursors[] = { 16, 24, 32, 48 };

static const struct panel_key	f12_key[] = {
	{ "+", "increase", "increase selected setting; on/off: on, "
	    "acceleration: adaptive", PANEL_S_ROWS | F12_S_STEP },
	{ "-", "decrease", "decrease selected setting; on/off: off, "
	    "acceleration: flat", PANEL_S_ROWS | F12_S_STEP },
	{ "Enter", "change", "on time zone: type a city, Enter saves it",
	    PANEL_S_ROWS | F12_S_ZONE },
	{ "t", "test tone", "play a short tone: left, then right",
	    PANEL_S_ROWS },
};

static const char *const	f12_note[] = {
	"A change saves at once.  Each world keeps its own settings.",
	"speed: -1.0 slow to 1.0 fast, in steps of 0.1",
	"cursor size: 16, 24, 32 or 48 px",
	"repeat delay: 100 to 2000 ms, in steps of 50",
	"repeat rate: 5 to 100 per second, in steps of 5",
	"time zone: this world's clocks, and each program started after a "
	    "change",
	"time zone: some video sites stop a video in UTC",
	"output: + turns the onboard card on, - off, which frees it",
	"output shows ready, playing, or what is wrong; - then + starts "
	    "the card again",
	"volume: 0 to 100%, in steps of 5; also the volume keys",
	"test tone: plays at the volume set, on any row",
	"a session's row: - yanks its sound, + gives it back",
	"microphone: + and - step through the sessions, then off; "
	    "never saved",
	"also: = and keypad + / -",
};

const struct panel_keys	f12_keys = {
	f12_key, sizeof(f12_key) / sizeof(f12_key[0]),
	f12_note, sizeof(f12_note) / sizeof(f12_note[0]),
	PANEL_S_ROWS | F12_S_STEP | F12_S_ZONE
};

/* Each header and the first row under it. */
static const struct {
	const char	*name;
	int		 row;
} f12_head[] = {
	{ "POINTER", F12_SPEED }, { "KEYBOARD", F12_DELAY },
	{ "TIME", F12_ZONE }, { "SOUND", F12_OUTPUT }
};
#define F12_HEADS	((int)(sizeof(f12_head) / sizeof(f12_head[0])))

static const char *const	f12_name[F12_ROWS] = {
	"speed", "acceleration", "natural scroll", "tap to click",
	"left-handed", "cursor size", "repeat delay", "repeat rate",
	"time zone", "output", "volume", "mute", "mic volume"
};

/* The first line of F12's own: past the failed save and its blank. */
static int
f12_top(bool msg)
{
	return (msg ? 3 : 1);
}

int
f12_state(int sel)
{
	return (PANEL_S_ROWS | (sel == F12_ZONE ? F12_S_ZONE : F12_S_STEP));
}

int
f12_sel_line(int sel, bool msg)
{
	int	i, n = 0;

	/* Its header and those before it, a blank over each but the first. */
	for (i = 0; i < F12_HEADS && f12_head[i].row <= sel; i++)
		n += i > 0 ? 2 : 1;
	return (f12_top(msg) + sel + n);
}

static const char *
f12_on(uint8_t v)
{
	return (v == KEYS_SET_ON ? "on" : "off");
}

/*
 * The output's value: off as set, else as the monitor said it is.  On, its
 * last answer still off or none yet: starting.
 */
static const char *
f12_out(const struct keys_settings *s, const struct f12_snd *snd)
{
	if (s->sound == KEYS_SET_OFF)
		return ("off");
	switch (snd->out) {
	case HELPER_SOUND_OUT_NONE:
		return ("no card");
	case HELPER_SOUND_OUT_DEAD:
		return ("card did not start");
	case HELPER_SOUND_OUT_REFUSED:
		return ("card refused");
	case HELPER_SOUND_OUT_GONE:
		return ("card gone");
	case HELPER_SOUND_OUT_AMP:
		return ("speakers did not turn on");
	case HELPER_SOUND_OUT_READY:
		return ("ready");
	case HELPER_SOUND_OUT_PLAYING:
		return ("playing");
	default:
		return ("starting");
	}
}

int
f12_lines(const struct f12_snd *snd)
{
	return (F12_LINES + snd->n + 1);
}

int
f12_rows(const struct f12_snd *snd)
{
	return (F12_ROWS + snd->n + 1);
}

int
f12_mic_row(const struct f12_snd *snd)
{
	return (F12_ROWS + snd->n);
}

void
f12_line(char *raw, size_t len, int idx, const struct keys_settings *s,
    const char *msg, const struct f12_snd *snd)
{
	char	v[KEYS_ZONE_LEN], why[256];
	int	i, row;

	raw[0] = '\0';
	if (msg[0] != '\0' && idx == 1) {
		(void)snprintf(why, sizeof(why), "failed: %s", msg);
		(void)panel_status(raw, len, snd->tone ? "test tone" : "save",
		    why);
		return;
	}
	for (i = 0; i < F12_HEADS; i++)
		if (idx == f12_sel_line(f12_head[i].row, msg[0] != '\0') -
		    1) {
			(void)snprintf(raw, len, "%s", f12_head[i].name);
			return;
		}
	for (row = 0; row < f12_rows(snd) &&
	    f12_sel_line(row, msg[0] != '\0') != idx; row++)
		;
	if (row >= f12_rows(snd))
		return;		/* a blank, or past the last */
	if (row == f12_mic_row(snd)) {
		if (snd->mic < 1 || snd->mic > snd->n)
			(void)snprintf(why, sizeof(why), "off");
		else
			(void)snprintf(why, sizeof(why), "on for %s",
			    snd->name[snd->mic - 1]);
		(void)panel_status(raw, len, "microphone", why);
		return;
	}
	if (row >= F12_ROWS) {
		(void)panel_status(raw, len, snd->name[row - F12_ROWS],
		    snd->on[row - F12_ROWS] ? "on" : "off");
		return;
	}
	switch (row) {
	case F12_SPEED:
		(void)snprintf(v, sizeof(v), "%+.1f", (s->speed - 11) / 10.0);
		break;
	case F12_PROFILE:
		(void)snprintf(v, sizeof(v), "%s", s->profile == KEYS_SET_FLAT ?
		    "flat" : "adaptive");
		break;
	case F12_NATURAL:
		(void)snprintf(v, sizeof(v), "%s", f12_on(s->natural));
		break;
	case F12_TAP:
		(void)snprintf(v, sizeof(v), "%s", f12_on(s->tap));
		break;
	case F12_LEFT:
		(void)snprintf(v, sizeof(v), "%s", f12_on(s->left));
		break;
	case F12_CURSOR:
		(void)snprintf(v, sizeof(v), "%u px", s->cursor);
		break;
	case F12_DELAY:
		(void)snprintf(v, sizeof(v), "%u ms", s->delay);
		break;
	case F12_RATE:
		(void)snprintf(v, sizeof(v), "%u per second", s->rate);
		break;
	case F12_ZONE:
		(void)snprintf(v, sizeof(v), "%s", s->zone[0] != '\0' ?
		    s->zone : "UTC");
		break;
	case F12_OUTPUT:
		(void)snprintf(v, sizeof(v), "%s", f12_out(s, snd));
		break;
	case F12_VOLUME:
		(void)snprintf(v, sizeof(v), "%u%%", s->volume - 1);
		break;
	case F12_MIC_VOLUME:
		(void)snprintf(v, sizeof(v), "%u%%", s->mic - 1);
		break;
	default:
		(void)snprintf(v, sizeof(v), "%s", f12_on(s->mute));
		break;
	}
	(void)panel_status(raw, len, f12_name[row], v);
}

void
f12_step(struct keys_settings *s, int row, int dir)
{
	size_t	i, n = sizeof(f12_cursors) / sizeof(f12_cursors[0]);
	uint8_t	on = dir > 0 ? KEYS_SET_ON : KEYS_SET_OFF;
	int	v;

	switch (row) {
	case F12_SPEED:
		v = s->speed + dir;
		s->speed = (uint8_t)(v < 1 ? 1 : v > KEYS_SET_SPEED_MAX ?
		    KEYS_SET_SPEED_MAX : v);
		break;
	case F12_PROFILE:
		s->profile = dir > 0 ? KEYS_SET_ADAPTIVE : KEYS_SET_FLAT;
		break;
	case F12_NATURAL:
		s->natural = on;
		break;
	case F12_TAP:
		s->tap = on;
		break;
	case F12_LEFT:
		s->left = on;
		break;
	case F12_CURSOR:
		/* The first size at or past it; down, the one before. */
		for (i = 0; i < n - 1 && f12_cursors[i] < s->cursor; i++)
			;
		if (dir < 0)
			i = i > 0 ? i - 1 : 0;
		else if (f12_cursors[i] == s->cursor && i < n - 1)
			i++;
		s->cursor = f12_cursors[i];
		break;
	case F12_DELAY:
		v = s->delay + dir * F12_DELAY_STEP;
		s->delay = (uint16_t)(v < KEYS_SET_DELAY_MIN ?
		    KEYS_SET_DELAY_MIN : v > KEYS_SET_DELAY_MAX ?
		    KEYS_SET_DELAY_MAX : v);
		break;
	case F12_RATE:
		v = s->rate + dir * F12_RATE_STEP;
		s->rate = (uint8_t)(v < F12_RATE_STEP ? F12_RATE_STEP :
		    v > KEYS_SET_RATE_MAX ? KEYS_SET_RATE_MAX : v);
		break;
	case F12_OUTPUT:
		s->sound = on;
		break;
	case F12_VOLUME:
		v = s->volume + dir * F12_VOLUME_STEP;
		s->volume = (uint8_t)(v < 1 ? 1 : v > KEYS_SET_VOLUME_MAX ?
		    KEYS_SET_VOLUME_MAX : v);
		break;
	case F12_MIC_VOLUME:
		v = s->mic + dir * F12_VOLUME_STEP;
		s->mic = (uint8_t)(v < 1 ? 1 : v > KEYS_SET_VOLUME_MAX ?
		    KEYS_SET_VOLUME_MAX : v);
		break;
	default:
		s->mute = on;
		break;
	}
}

int
f12_sound_key(struct keys_settings *s, xkb_keysym_t sym)
{
	if (sym != XKB_KEY_XF86AudioRaiseVolume &&
	    sym != XKB_KEY_XF86AudioLowerVolume && sym != XKB_KEY_XF86AudioMute)
		return (F12_NONE);
	if (s->sound == KEYS_SET_OFF)
		return (F12_REFUSED);
	if (sym == XKB_KEY_XF86AudioMute)
		s->mute = s->mute == KEYS_SET_ON ? KEYS_SET_OFF : KEYS_SET_ON;
	else {
		f12_step(s, F12_VOLUME, sym == XKB_KEY_XF86AudioRaiseVolume ?
		    1 : -1);
		s->mute = KEYS_SET_OFF;
	}
	return (F12_CHANGED);
}

int
f12_mic_key(const struct f12_snd *snd, const char *focus, bool locked,
    char *name, size_t len)
{
	name[0] = '\0';
	if (snd->mic > 0)
		return (F12_MIC);
	if (locked || focus == NULL || focus[0] == '\0')
		return (F12_REFUSED);
	(void)strlcpy(name, focus, len);
	return (F12_MIC);
}

const char *
f12_zone_pick(const char *typed)
{
	const char	*m;
	size_t		 n = zone_match(typed, &m, 1);

	/* The whole name comes first, and only it is as long as typed. */
	return (n == 1 || (n > 1 && strlen(m) == strlen(typed)) ? m : NULL);
}

void
f12_zone_box(struct f12_pop *e, const char *typed)
{
	const char	*m[F12_FOUND];
	size_t		 i, n = zone_match(typed, m, F12_FOUND);
	void		(*answer)(enum panel_answer, const char *, size_t,
			    enum key_trust, void *) = e->p.answer;

	memset(e, 0, sizeof(*e));
	e->p.answer = answer;
	e->p.ask = "Change time zone?";
	if (typed[0] == '\0')
		(void)snprintf(e->found, sizeof(e->found), "Example: Chicago");
	else if (n == 0)
		(void)snprintf(e->found, sizeof(e->found), "Found: none");
	else if (n == 1)
		(void)snprintf(e->found, sizeof(e->found), "Found: %s", m[0]);
	else
		(void)snprintf(e->found, sizeof(e->found), "Found: %zu", n);
	e->p.body[0] = e->found;
	for (i = 0; n > 1 && i < n && i < F12_FOUND; i++) {
		(void)snprintf(e->name[i], sizeof(e->name[i]), "  %s", m[i]);
		e->p.body[i + 1] = e->name[i];
	}
	(void)snprintf(e->field, sizeof(e->field), "Name        %s_", typed);
	e->p.field = e->field;
	e->p.key = "Enter";
	e->p.label = "save";
}

const char *
f12_tone_why(const struct keys_settings *s)
{
	if (s->sound == KEYS_SET_OFF)
		return ("the output is off");
	if (s->mute == KEYS_SET_ON)
		return ("mute is on");
	return (s->volume == 1 ? "the volume is 0%" : NULL);
}

int
f12_change(struct keys_settings *s, struct f12_snd *snd, int row,
    xkb_keysym_t sym, enum key_trust key, bool real, bool drawn)
{
	int	dir = 0;

	/* = is + without Shift; the keypad's + and - the same. */
	if (sym == XKB_KEY_plus || sym == XKB_KEY_equal ||
	    sym == XKB_KEY_KP_Add)
		dir = 1;
	else if (sym == XKB_KEY_minus || sym == XKB_KEY_KP_Subtract)
		dir = -1;
	else if (sym != XKB_KEY_t && (row != F12_ZONE ||
	    (sym != XKB_KEY_Return && sym != XKB_KEY_KP_Enter)))
		return (F12_NONE);
	if (!panel_may_act(key, KEY_REAL, real, drawn))
		return (F12_REFUSED);
	snd->tone = sym == XKB_KEY_t;
	if (snd->tone)
		return (F12_TONE);
	if (row == F12_ZONE)
		return (dir == 0 ? F12_ASK : F12_NONE);
	if (row == f12_mic_row(snd)) {
		/* Off, each session, off: 0 to n, round. */
		snd->mic = (snd->mic + (dir > 0 ? 1 : snd->n)) % (snd->n + 1);
		return (F12_MIC);
	}
	if (row >= F12_ROWS) {
		if (row >= f12_rows(snd))
			return (F12_NONE);
		snd->on[row - F12_ROWS] = dir > 0;
		return (F12_SESSION);
	}
	f12_step(s, row, dir);
	return (F12_CHANGED);
}
