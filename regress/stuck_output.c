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
 * Loaded before swm-wl's libraries: the first monitor, HEADLESS-1, does
 * not go off, as on a console that swm-wl has lost.
 */

#define _GNU_SOURCE		/* RTLD_NEXT */

#include <dlfcn.h>
#include <string.h>

#include <wlr/types/wlr_output.h>

bool
wlr_output_commit_state(struct wlr_output *o,
    const struct wlr_output_state *st)
{
	static bool	(*real)(struct wlr_output *,
			    const struct wlr_output_state *);

	if (real == NULL)
		*(void **)&real = dlsym(RTLD_NEXT, "wlr_output_commit_state");
	if ((st->committed & WLR_OUTPUT_STATE_ENABLED) && !st->enabled &&
	    strcmp(o->name, "HEADLESS-1") == 0)
		return (false);
	return (real(o, st));
}
