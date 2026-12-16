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
 * for a session, each output shows "MIC ON: <session>" at its top right,
 * in the dom0's own tree above every guest surface, the bar and the
 * lock: no guest covers it, and the lock screen shows it.  The mark
 * follows what the monitor last said (F12's rows, wl_panel.c), and is
 * drawn again as the outputs change.
 */

#include "wl.h"

#define MIC_FG		0xffffffffu	/* white on red */
#define MIC_BG		0xffcc0000u
#define MIC_PAD		6

static struct wlr_scene_tree	*mic_tree;
static struct wl_listener	 mic_layout_change;
static char			 mic_who[64];	/* "" off */

/* Every output's mark drawn again, or none when the microphone is off. */
static void
mic_draw(void)
{
	struct wlr_scene_node		*n, *tmp;
	struct wlr_output_layout_output	*lo;
	struct wlr_scene_buffer		*sb;
	struct wlr_buffer		*buf;
	struct wlr_box			 box;
	char				 text[96];
	int				 w, h;

	if (mic_tree == NULL)
		return;
	wl_list_for_each_safe(n, tmp, &mic_tree->children, link)
		wlr_scene_node_destroy(n);
	if (mic_who[0] == '\0' || !bar_font_ready())
		return;
	(void)snprintf(text, sizeof(text), "MIC ON: %s", mic_who);
	w = bar_text_width(text) + 2 * MIC_PAD;
	h = bar_font_height() + MIC_PAD;
	wl_list_for_each(lo, &output_layout->outputs, link) {
		wlr_output_layout_get_box(output_layout, lo->output, &box);
		if (box.width < w || box.height < h)
			continue;
		if ((buf = bar_text_buffer(text, w, h, MIC_PAD, MIC_FG,
		    MIC_BG)) == NULL)
			continue;
		sb = wlr_scene_buffer_create(mic_tree, buf);
		wlr_buffer_drop(buf);
		if (sb != NULL)
			wlr_scene_node_set_position(&sb->node,
			    box.x + box.width - w, box.y);
	}
}

static void
mic_layout_change_handler(struct wl_listener *listener, void *data)
{
	(void)listener;
	(void)data;
	mic_draw();
}

void
mic_setup(struct wlr_scene_tree *root)
{
	if ((mic_tree = wlr_scene_tree_create(root)) == NULL)
		errx(1, "mic_setup: wlr_scene_tree_create failed");
	mic_layout_change.notify = mic_layout_change_handler;
	wl_signal_add(&output_layout->events.change, &mic_layout_change);
}

void
mic_cleanup(void)
{
	if (mic_tree == NULL)
		return;
	wl_list_remove(&mic_layout_change.link);
	wlr_scene_node_destroy(&mic_tree->node);
	mic_tree = NULL;
}

void
mic_mark(const char *who)
{
	if (strcmp(who, mic_who) == 0)
		return;
	(void)strlcpy(mic_who, who, sizeof(mic_who));
	if (who[0] != '\0')
		warnx("mic: on for %s, marked", who);
	else
		warnx("mic: off, unmarked");
	mic_draw();
}
