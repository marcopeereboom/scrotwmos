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
 * An output on or off, as a power tool that runs on asks for it.
 *
 * It finds the output, says READY, and for each "on" or "off" line on
 * stdin asks for that, saying SENT on|off once the compositor has
 * answered, and MODE on|off for each word of the compositor on what it
 * is.  EOF ends it.
 *
 * Usage: wl_power output
 */

#include <err.h>
#include <stdio.h>
#include <string.h>

#include <wayland-client.h>

#include "wlr-output-power-management-unstable-v1-client.h"

static struct zwlr_output_power_manager_v1	*mgr;
static struct wl_output				*found;
static const char				*wanted;

static void
out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw,
    int32_t ph, int32_t sub, const char *make, const char *model, int32_t t)
{
}

static void
out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h,
    int32_t refresh)
{
}

static void
out_done(void *d, struct wl_output *o)
{
}

static void
out_scale(void *d, struct wl_output *o, int32_t factor)
{
}

static void
out_name(void *d, struct wl_output *o, const char *name)
{
	if (strcmp(name, wanted) == 0)
		found = o;
}

static void
out_description(void *d, struct wl_output *o, const char *text)
{
}

static const struct wl_output_listener out_listener = {
	.geometry = out_geometry,
	.mode = out_mode,
	.done = out_done,
	.scale = out_scale,
	.name = out_name,
	.description = out_description,
};

static void
power_mode(void *d, struct zwlr_output_power_v1 *pw, uint32_t mode)
{
	printf("MODE %s\n", mode == ZWLR_OUTPUT_POWER_V1_MODE_ON ? "on" :
	    "off");
	fflush(stdout);
}

static void
power_failed(void *d, struct zwlr_output_power_v1 *pw)
{
	printf("FAILED\n");
	fflush(stdout);
}

static const struct zwlr_output_power_v1_listener power_listener = {
	.mode = power_mode,
	.failed = power_failed,
};

static void
global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
    uint32_t version)
{
	struct wl_output	*o;

	if (strcmp(iface, zwlr_output_power_manager_v1_interface.name) == 0)
		mgr = wl_registry_bind(r, name,
		    &zwlr_output_power_manager_v1_interface, 1);
	else if (strcmp(iface, wl_output_interface.name) == 0 &&
	    version >= 4) {
		o = wl_registry_bind(r, name, &wl_output_interface, 4);
		wl_output_add_listener(o, &out_listener, NULL);
	}
}

static void
global_remove(void *d, struct wl_registry *r, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = {
	.global = global,
	.global_remove = global_remove,
};

int
main(int argc, char **argv)
{
	struct wl_display		*dpy;
	struct zwlr_output_power_v1	*pw;
	char				 line[16];

	if (argc != 2)
		errx(1, "usage: wl_power output");
	wanted = argv[1];
	if ((dpy = wl_display_connect(NULL)) == NULL)
		errx(1, "cannot connect");
	wl_registry_add_listener(wl_display_get_registry(dpy),
	    &registry_listener, NULL);
	wl_display_roundtrip(dpy);
	wl_display_roundtrip(dpy);
	if (mgr == NULL || found == NULL)
		errx(1, "no output power manager, or no %s", wanted);
	pw = zwlr_output_power_manager_v1_get_output_power(mgr, found);
	zwlr_output_power_v1_add_listener(pw, &power_listener, NULL);
	wl_display_roundtrip(dpy);
	printf("READY\n");
	fflush(stdout);
	while (fgets(line, sizeof(line), stdin) != NULL) {
		line[strcspn(line, "\n")] = '\0';
		zwlr_output_power_v1_set_mode(pw, strcmp(line, "on") == 0 ?
		    ZWLR_OUTPUT_POWER_V1_MODE_ON :
		    ZWLR_OUTPUT_POWER_V1_MODE_OFF);
		if (wl_display_roundtrip(dpy) == -1)
			errx(1, "the compositor is gone");
		printf("SENT %s\n", line);
		fflush(stdout);
	}
	wl_display_disconnect(dpy);
	return (0);
}
