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

#include "remote.h"

#include <stdio.h>
#include <string.h>

#include "swm-remote-v1-client.h"

struct remote			 remote;
static struct swm_remote_v1	*obj;
static void			(*state_told)(bool);
static void			(*menu_told)(void);

static void
on_output(void *d, struct swm_remote_v1 *o, const char *name)
{
	(void)snprintf(remote.output, sizeof(remote.output), "%s", name);
}

static void
on_state(void *d, struct swm_remote_v1 *o, uint32_t there, uint32_t lock)
{
	remote.remote = there != 0;
	remote.lock = lock != 0;
	if (state_told != NULL)
		state_told(true);
}

static void
on_failed(void *d, struct swm_remote_v1 *o)
{
	if (state_told != NULL)
		state_told(false);
}

static void
tell_menu(void)
{
	if (menu_told != NULL)
		menu_told();
}

static void
on_locked(void *d, struct swm_remote_v1 *o, uint32_t locked)
{
	remote.locked = locked != 0;
	tell_menu();
}

static void
on_taken(void *d, struct swm_remote_v1 *o)
{
	remote.taken = true;
	tell_menu();
}

static void
on_windows(void *d, struct swm_remote_v1 *o, uint32_t n)
{
	remote.windows = n;
	tell_menu();
}

static const struct swm_remote_v1_listener listener = {
	.output = on_output,
	.state = on_state,
	.failed = on_failed,
	.locked = on_locked,
	.taken = on_taken,
	.windows = on_windows,
};

void
remote_bind(struct wl_registry *r, uint32_t name, uint32_t ver,
    void (*told)(bool))
{
	state_told = told;
	/* The object that attached stays: its end locks the desktop. */
	if (obj != NULL)
		return;
	obj = wl_registry_bind(r, name, &swm_remote_v1_interface,
	    ver < 2 ? 1 : 2);
	remote.old = ver < 2;
	/* It cannot say, so what a lock forbids is forbidden. */
	remote.locked = remote.old;
	swm_remote_v1_add_listener(obj, &listener, NULL);
}

void
remote_reset(void)
{
	obj = NULL;
	memset(&remote, 0, sizeof(remote));
}

void
remote_move(bool away)
{
	if (away)
		swm_remote_v1_attach(obj);
	else
		swm_remote_v1_detach(obj);
}

void
remote_watch(bool on)
{
	if (obj == NULL)
		return;
	if (on)
		swm_remote_v1_watch(obj);
	else
		swm_remote_v1_leave(obj);
}

void
remote_menu(void (*told)(void))
{
	menu_told = told;
}

void
remote_lock(void)
{
	if (!remote.old)
		swm_remote_v1_lock(obj);
}

void
remote_quit(void)
{
	if (!remote.old)
		swm_remote_v1_quit(obj);
}

void
remote_count(void)
{
	if (!remote.old)
		swm_remote_v1_count(obj);
}
