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

#ifndef SWM_CONSOLE_OUTPUTS_H
#define SWM_CONSOLE_OUTPUTS_H

/*
 * The outputs of a compositor, as wlr-output-management has them: those
 * of one connection at a time.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <wayland-client.h>

struct head {
	struct zwlr_output_head_v1	*head;
	char				 name[64];
	bool				 enabled;
	int32_t				 w, h;
};

/* The manager; changed is called each time its state is whole. */
void			 outputs_bind(struct wl_registry *, uint32_t,
			    void (*)(void));
/* Forget all: the connection is gone, or goes. */
void			 outputs_reset(void);
const struct head	*outputs_find(const char *);
/* The nth, NULL past the last. */
const struct head	*outputs_get(size_t);
/*
 * One output on, in a size, and each other as it is.  done: 1, 0 when
 * refused, -1 when the outputs changed under it.  false: not asked, for
 * one is not answered, or there is no such output.
 */
bool			 outputs_set(const char *, uint32_t, uint32_t,
			    void (*)(int));

#endif
