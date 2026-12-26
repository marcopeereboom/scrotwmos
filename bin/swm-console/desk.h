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

#ifndef SWM_CONSOLE_DESK_H
#define SWM_CONSOLE_DESK_H

/*
 * The user's desktops: each swm-wl whose Wayland socket is in
 * XDG_RUNTIME_DIR, by the socket's name.  Each of these exits on an
 * error, with its reason.
 */

#include <signal.h>

#include <wayland-client.h>

#define MAX_DESKS	32

/* The caller's signal handler sets it: each wait here then exits, with 0. */
extern volatile sig_atomic_t	stopped;

/* XDG_RUNTIME_DIR. */
const char	*desk_dir(void);
/* The same, and it must be a directory of this user alone. */
const char	*desk_own_dir(void);
/* Print them; the exit status. */
int		 desk_list(void);
/* The one named, or with NULL WAYLAND_DISPLAY's, or the only one. */
const char	*desk_pick(const char *);
/* Start one with no monitor: argv[1] on are swm-wl's own. */
const char	*desk_new(char **);
/*
 * The desktop to its virtual output, by a connection that the caller
 * keeps: when that ends, the desktop locks.
 */
void		 desk_attach(struct wl_display *, const char *);
/* The desktop back to its monitors. */
void		 desk_detach(const char *);

#endif
