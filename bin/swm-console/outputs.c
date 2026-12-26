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

#include "outputs.h"

#include <err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wlr-output-management-unstable-v1-client.h"

#define MAX_HEADS	16

static struct zwlr_output_manager_v1		*out_mgr;
static struct head				 heads[MAX_HEADS];
static size_t					 nheads;
static uint32_t					 out_serial;
static bool					 out_ok;	/* it is whole */
static void					(*out_changed)(void);
static struct zwlr_output_configuration_v1	*out_cfg; /* not answered */
static void					(*cfg_done)(int);

static void
cfg_end(struct zwlr_output_configuration_v1 *c, int ok)
{
	zwlr_output_configuration_v1_destroy(c);
	out_cfg = NULL;
	cfg_done(ok);
}

static void
cfg_succeeded(void *d, struct zwlr_output_configuration_v1 *c)
{
	cfg_end(c, 1);
}

static void
cfg_failed(void *d, struct zwlr_output_configuration_v1 *c)
{
	cfg_end(c, 0);
}

static void
cfg_cancelled(void *d, struct zwlr_output_configuration_v1 *c)
{
	cfg_end(c, -1);
}

static const struct zwlr_output_configuration_v1_listener cfg_listener = {
	.succeeded = cfg_succeeded,
	.failed = cfg_failed,
	.cancelled = cfg_cancelled,
};

bool
outputs_set(const char *name, uint32_t w, uint32_t h, void (*done)(int))
{
	struct zwlr_output_configuration_head_v1	*ch;
	size_t						 i;
	bool						 it;

	if (out_mgr == NULL || !out_ok || out_cfg != NULL ||
	    outputs_find(name) == NULL)
		return (false);
	cfg_done = done;
	out_cfg = zwlr_output_manager_v1_create_configuration(out_mgr,
	    out_serial);
	zwlr_output_configuration_v1_add_listener(out_cfg, &cfg_listener,
	    NULL);
	/* A configuration names every output. */
	for (i = 0; i < nheads; i++) {
		it = strcmp(heads[i].name, name) == 0;
		if (!it && !heads[i].enabled) {
			zwlr_output_configuration_v1_disable_head(out_cfg,
			    heads[i].head);
			continue;
		}
		ch = zwlr_output_configuration_v1_enable_head(out_cfg,
		    heads[i].head);
		if (it)
			zwlr_output_configuration_head_v1_set_custom_mode(ch,
			    (int32_t)w, (int32_t)h, 0);
	}
	zwlr_output_configuration_v1_apply(out_cfg);
	return (true);
}

const struct head *
outputs_find(const char *name)
{
	size_t	i;

	for (i = 0; i < nheads; i++)
		if (strcmp(heads[i].name, name) == 0)
			return (&heads[i]);
	return (NULL);
}

const struct head *
outputs_get(size_t i)
{
	return (i < nheads ? &heads[i] : NULL);
}

static void
head_name(void *d, struct zwlr_output_head_v1 *h, const char *name)
{
	size_t	i;

	for (i = 0; i < nheads; i++)
		if (heads[i].head == h)
			(void)snprintf(heads[i].name, sizeof(heads[i].name),
			    "%s", name);
}

static void
head_enabled(void *d, struct zwlr_output_head_v1 *h, int32_t on)
{
	size_t	i;

	for (i = 0; i < nheads; i++)
		if (heads[i].head == h)
			heads[i].enabled = on != 0;
}

static void
head_finished(void *d, struct zwlr_output_head_v1 *h)
{
	size_t	i;

	for (i = 0; i < nheads; i++)
		if (heads[i].head == h) {
			heads[i] = heads[--nheads];
			break;
		}
	zwlr_output_head_v1_destroy(h);
}

/* A mode's size, in its proxy's user data till the mode is finished. */
struct mode {
	int32_t	w, h;
};

static void
mode_size(void *d, struct zwlr_output_mode_v1 *m, int32_t w, int32_t h)
{
	struct mode	*md = d;

	md->w = w;
	md->h = h;
}

static void
mode_refresh(void *d, struct zwlr_output_mode_v1 *m, int32_t r)
{
}

static void
mode_preferred(void *d, struct zwlr_output_mode_v1 *m)
{
}

static void
mode_finished(void *d, struct zwlr_output_mode_v1 *m)
{
	free(d);
	zwlr_output_mode_v1_destroy(m);
}

static const struct zwlr_output_mode_v1_listener mode_listener = {
	.size = mode_size,
	.refresh = mode_refresh,
	.preferred = mode_preferred,
	.finished = mode_finished,
};

static void
head_mode(void *d, struct zwlr_output_head_v1 *h,
    struct zwlr_output_mode_v1 *m)
{
	struct mode	*md;

	if ((md = calloc(1, sizeof(*md))) == NULL)
		err(1, "calloc");
	zwlr_output_mode_v1_add_listener(m, &mode_listener, md);
}

static void
head_description(void *d, struct zwlr_output_head_v1 *h, const char *s)
{
}

static void
head_pair(void *d, struct zwlr_output_head_v1 *h, int32_t a, int32_t b)
{
}

static void
head_current(void *d, struct zwlr_output_head_v1 *h,
    struct zwlr_output_mode_v1 *m)
{
	const struct mode	*md = zwlr_output_mode_v1_get_user_data(m);
	size_t			 i;

	for (i = 0; i < nheads; i++)
		if (heads[i].head == h) {
			heads[i].w = md->w;
			heads[i].h = md->h;
		}
}

static void
head_transform(void *d, struct zwlr_output_head_v1 *h, int32_t t)
{
}

static void
head_scale(void *d, struct zwlr_output_head_v1 *h, wl_fixed_t s)
{
}

static const struct zwlr_output_head_v1_listener head_listener = {
	.name = head_name,
	.description = head_description,
	.physical_size = head_pair,
	.mode = head_mode,
	.enabled = head_enabled,
	.current_mode = head_current,
	.position = head_pair,
	.transform = head_transform,
	.scale = head_scale,
	.finished = head_finished,
};

static void
mgr_head(void *d, struct zwlr_output_manager_v1 *m,
    struct zwlr_output_head_v1 *h)
{
	if (nheads == MAX_HEADS)
		errx(1, "more than %d outputs", MAX_HEADS);
	memset(&heads[nheads], 0, sizeof(heads[nheads]));
	heads[nheads++].head = h;
	zwlr_output_head_v1_add_listener(h, &head_listener, NULL);
}

static void
mgr_done(void *d, struct zwlr_output_manager_v1 *m, uint32_t serial)
{
	out_serial = serial;
	out_ok = true;
	if (out_changed != NULL)
		out_changed();
}

static void
mgr_finished(void *d, struct zwlr_output_manager_v1 *m)
{
	out_ok = false;
}

static const struct zwlr_output_manager_v1_listener mgr_listener = {
	.head = mgr_head,
	.done = mgr_done,
	.finished = mgr_finished,
};

void
outputs_bind(struct wl_registry *r, uint32_t name, void (*changed)(void))
{
	out_changed = changed;
	out_mgr = wl_registry_bind(r, name,
	    &zwlr_output_manager_v1_interface, 1);
	zwlr_output_manager_v1_add_listener(out_mgr, &mgr_listener, NULL);
}

void
outputs_reset(void)
{
	out_mgr = NULL;
	out_cfg = NULL;
	out_ok = false;
	nheads = 0;
}
