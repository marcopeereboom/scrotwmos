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

#ifndef SWM_CONSOLE_REMOTE_H
#define SWM_CONSOLE_REMOTE_H

/* swm-remote-v1: the desktop off its monitors, and back.  One at a time. */

#include <stdbool.h>
#include <stdint.h>

#include <wayland-client.h>

struct remote {
	char	output[64];	/* the virtual output; "": no swm-wl's */
	bool	remote;		/* the desktop is on it */
	bool	lock;		/* there is a lock program */
	bool	locked;		/* the desktop is locked */
	bool	taken;		/* another client has it now */
	uint32_t windows;
	bool	old;		/* version 1: it has no lock, quit, count */
};

extern struct remote	 remote;

/* told is called at each state, and at a move refused, with false. */
void	 remote_bind(struct wl_registry *, uint32_t, uint32_t,
	    void (*)(bool));
/* changed is called at locked, taken and windows. */
void	 remote_menu(void (*)(void));
/* Forget all: the connection is gone, or goes. */
void	 remote_reset(void);
/* The desktop to the virtual output, or back; told says how it went. */
void	 remote_move(bool);
/* A person sees it through this program, or nobody does. */
void	 remote_watch(bool);
/* Lock it where it is; end it; ask for windows.  Nothing on an old one. */
void	 remote_lock(void);
void	 remote_quit(void);
void	 remote_count(void);

#endif
