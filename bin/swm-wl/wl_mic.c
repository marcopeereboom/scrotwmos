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
 * wl_mic.c -- the microphone's mark.  While F12 has the microphone on
 * for a session, the bar shows "MIC ON: <session>" after its last
 * section, whatever bar_format says.  The mark follows what the monitor
 * last said (F12's rows, wl_panel.c).
 */

#include "wl.h"

static char	mic_who[64];	/* "" off */
static char	mic_text[96];

const char *
mic_bar_mark(void)
{
	return (mic_text);
}

void
mic_mark(const char *who)
{
	if (strcmp(who, mic_who) == 0)
		return;
	(void)strlcpy(mic_who, who, sizeof(mic_who));
	if (who[0] != '\0') {
		(void)snprintf(mic_text, sizeof(mic_text), "MIC ON: %s", who);
		warnx("mic: on for %s, marked", who);
	} else {
		mic_text[0] = '\0';
		warnx("mic: off, unmarked");
	}
	bar_update();
}
