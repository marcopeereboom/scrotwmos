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
 * swm-remote-v1: a client moves the desktop off its monitors and back
 * (main.c does it), and says when a person watches it there.
 */

#include <stdbool.h>
#include <stdlib.h>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>

#include "wl.h"

#include "swm-remote-v1-protocol.h"
#include "swm-remote-v1-code.c"

struct viewer {
	struct wl_list		 link;
	struct wl_resource	*res;
	bool			 watches;
	bool			 attached;	/* the desktop, by it */
};

static struct wl_list	 viewers;
static struct wl_global	*global;
static bool		 shut;		/* the last locked event */

static void
handle_destroy(struct wl_client *c, struct wl_resource *res)
{
	wl_resource_destroy(res);
}

/* Version 2 has what a menu needs; a client of version 1 ends at it. */
static bool
knows_menu(struct wl_resource *res)
{
	return (wl_resource_get_version(res) >=
	    SWM_REMOTE_V1_LOCKED_SINCE_VERSION);
}

static void
handle_attach(struct wl_client *c, struct wl_resource *res)
{
	struct viewer	*v = wl_resource_get_user_data(res), *o;

	if (!desktop_attach()) {
		swm_remote_v1_send_failed(res);
		return;
	}
	wl_list_for_each(o, &viewers, link) {
		if (o == v || (!o->attached && !o->watches))
			continue;
		o->attached = o->watches = false;
		if (knows_menu(o->res))
			swm_remote_v1_send_taken(o->res);
	}
	if (v != NULL)
		v->attached = true;
}

static void
handle_detach(struct wl_client *c, struct wl_resource *res)
{
	if (!desktop_detach())
		swm_remote_v1_send_failed(res);
}

static void
handle_watch(struct wl_client *c, struct wl_resource *res)
{
	struct viewer	*v = wl_resource_get_user_data(res);

	if (v != NULL)
		v->watches = true;
}

static void
handle_leave(struct wl_client *c, struct wl_resource *res)
{
	struct viewer	*v = wl_resource_get_user_data(res);

	if (v == NULL || !v->watches)
		return;
	v->watches = false;
	if (!remote_watched())
		desktop_unwatched();
}

static void
handle_lock(struct wl_client *c, struct wl_resource *res)
{
	desktop_shut();
}

static void
handle_quit(struct wl_client *c, struct wl_resource *res)
{
	warnx("a client ends the desktop");
	desktop_quit();
}

static void
handle_count(struct wl_client *c, struct wl_resource *res)
{
	swm_remote_v1_send_windows(res, desktop_windows());
}

static const struct swm_remote_v1_interface remote_impl = {
	.destroy = handle_destroy,
	.attach = handle_attach,
	.detach = handle_detach,
	.watch = handle_watch,
	.leave = handle_leave,
	.lock = handle_lock,
	.quit = handle_quit,
	.count = handle_count,
};

static void
viewer_gone(struct wl_resource *res)
{
	struct viewer	*v = wl_resource_get_user_data(res);

	if (v == NULL)
		return;
	wl_list_remove(&v->link);
	if ((v->watches || v->attached) && !remote_watched())
		desktop_unwatched();
	free(v);
}

static void
bind_remote(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
	struct viewer	*v;

	if ((v = calloc(1, sizeof(*v))) == NULL ||
	    (v->res = wl_resource_create(c, &swm_remote_v1_interface,
	    (int)version, id)) == NULL) {
		free(v);
		wl_client_post_no_memory(c);
		return;
	}
	wl_resource_set_implementation(v->res, &remote_impl, v, viewer_gone);
	wl_list_insert(&viewers, &v->link);
	swm_remote_v1_send_output(v->res, desktop_output());
	swm_remote_v1_send_state(v->res, desktop_remote(),
	    desktop_can_lock());
	if (knows_menu(v->res))
		swm_remote_v1_send_locked(v->res, shut);
}

/* Whether a person sees the desktop through some client. */
bool
remote_watched(void)
{
	struct viewer	*v;

	wl_list_for_each(v, &viewers, link)
		if (v->watches)
			return (true);
	return (false);
}

/* The desktop moved, or was asked to and is there: to every client. */
void
remote_tell(void)
{
	struct viewer	*v;

	wl_list_for_each(v, &viewers, link)
		swm_remote_v1_send_state(v->res, desktop_remote(),
		    desktop_can_lock());
}

/* The desktop is locked, or open: to every client, when it changes. */
void
remote_locked(bool on)
{
	struct viewer	*v;

	if (on == shut || global == NULL)
		return;
	shut = on;
	wl_list_for_each(v, &viewers, link)
		if (knows_menu(v->res))
			swm_remote_v1_send_locked(v->res, on);
}

void
remote_start(struct wl_display *dpy)
{
	wl_list_init(&viewers);
	shut = session_locked();
	global = wl_global_create(dpy, &swm_remote_v1_interface, 2, NULL,
	    bind_remote);
}

/* Before the clients go: their end is no person's leave. */
void
remote_stop(void)
{
	struct viewer	*v, *nxt;

	if (global == NULL)
		return;
	wl_list_for_each_safe(v, nxt, &viewers, link) {
		wl_resource_set_user_data(v->res, NULL);
		wl_list_remove(&v->link);
		free(v);
	}
	wl_global_destroy(global);
	global = NULL;
}
