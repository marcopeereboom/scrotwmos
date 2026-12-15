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

/* usb_floor.c -- the USB devices a box lets in: see usb_floor.h. */

#include "lib/libsession/usb_floor.h"
#include "lib/libcompat/strl.h"
#include "lib/libdigest/sha256.h"

#include <dirent.h>
#include <err.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* An input's bustype when it is on USB itself. */
#define USB_BUS_USB	"0003"
/* The key bits a keyboard has: KEY_ENTER and KEY_A (input-event-codes.h). */
#define USB_KEY_ENTER	28
#define USB_KEY_A	30

void
usb_ident(const struct bus_dev_usb *u, const char *tag, const char *where,
    struct usb_ident *r)
{
	struct sha256_ctx	c;
	size_t			i;

	memset(r, 0, sizeof(*r));
	sha256_init(&c);
	sha256_update(&c, tag, strlen(tag) + 1);
	sha256_update(&c, where, strlen(where) + 1);
	for (i = 0; i < BUS_DEV_ATTRS; i++)
		if (i != BUS_DEV_BCD)
			sha256_update(&c, u->attr[i], strlen(u->attr[i]) + 1);
	for (i = 0; i < BUS_DEV_STRS; i++)
		sha256_update(&c, u->str[i], strlen(u->str[i]) + 1);
	sha256_final(&c, r->id);
	(void)strlcpy(r->vendor, u->attr[BUS_DEV_VENDOR], sizeof(r->vendor));
	(void)strlcpy(r->product, u->attr[BUS_DEV_PRODUCT],
	    sizeof(r->product));
}

const char *
usb_why_words(enum usb_why w)
{
	static const char *const	words[] = { "held", "inside",
		"recorded", "a hub", "the floor", "the boot's settle",
		"the first keyboard", "a keyboard after boot" };

	return ((size_t)w < sizeof(words) / sizeof(words[0]) ? words[w] :
	    "held");
}

/* The floor's index of the device at port, or -1 for none. */
static int
floor_find(const struct usb_floor *f, const char *sysroot, const char *port)
{
	struct bus_dev_usb	u;
	struct usb_ident	r;
	char			dir[PATH_MAX], v[2][USB_ID_HEX];
	size_t			i;

	if (f->n == 0 || snprintf(dir, sizeof(dir), "%s/bus/usb/devices/%s",
	    sysroot, port) >= (int)sizeof(dir) ||
	    sys_line(dir, "idVendor", v[0], sizeof(v[0])) != 0 ||
	    sys_line(dir, "idProduct", v[1], sizeof(v[1])) != 0)
		return (-1);
	/* Its strings read only when the floor has its ids: no lock else. */
	for (i = 0; i < f->n; i++)
		if (strcmp(f->kb[i].vendor, v[0]) == 0 &&
		    strcmp(f->kb[i].product, v[1]) == 0)
			break;
	if (i == f->n || sys_usb_dev(sysroot, port, &u) != 0)
		return (-1);
	usb_ident(&u, "floor", "", &r);
	for (i = 0; i < f->n; i++)
		if (memcmp(f->kb[i].id, r.id, USB_ID_LEN) == 0)
			return ((int)i);
	return (-1);
}

/* The device at port onto the floor, said when it has no room. */
static void
floor_add(struct usb_floor *f, const char *sysroot, const char *port)
{
	struct bus_dev_usb	u;

	if (floor_find(f, sysroot, port) >= 0 ||
	    sys_usb_dev(sysroot, port, &u) != 0)
		return;
	if (f->n == USB_FLOOR_MAX) {
		warnx("usb %s: the floor has no room", port);
		return;
	}
	usb_ident(&u, "floor", "", &f->kb[f->n++]);
}

void
usb_floor_drop(struct usb_floor *f, const char *sysroot, const char *port)
{
	int	i;

	if ((i = floor_find(f, sysroot, port)) >= 0)
		f->kb[i] = f->kb[--f->n];
}

/* Whether port's device is on a port inside the machine. */
static int
usb_inside(const char *sysroot, const char *port)
{
	char	dir[PATH_MAX], v[16];

	return (snprintf(dir, sizeof(dir), "%s/bus/usb/devices/%s/port",
	    sysroot, port) < (int)sizeof(dir) &&
	    sys_line(dir, "connect_type", v, sizeof(v)) == 0 &&
	    strcmp(v, "hardwired") == 0);
}

/*
 * Each root hub's interfaces held at their coming, and usbcore's default
 * the inside devices alone, as the command line set it: 0, or -1.
 */
static int
usb_hold(const char *sysroot)
{
	char	dir[PATH_MAX], v[4];

	if (sys_usb_hold(sysroot) != 0 || snprintf(dir, sizeof(dir),
	    "%s/module/usbcore/parameters", sysroot) >= (int)sizeof(dir) ||
	    sys_line(dir, "authorized_default", v, sizeof(v)) != 0 ||
	    strcmp(v, "2") != 0)
		return (-1);
	return (0);
}

/*
 * The device at port let in: authorized, then its interfaces of want's
 * classes (sys_usb_ifaces_let); one an interface of failed is put out
 * again, whole.  0, or -1 (said).
 */
static int
usb_let(const char *sysroot, const char *port,
    const uint8_t want[SYS_USB_SET])
{
	char	path[PATH_MAX];
	int	net = 0;

	if (snprintf(path, sizeof(path), "%s/bus/usb/devices/%s/authorized",
	    sysroot, port) >= (int)sizeof(path) || sys_put(path, "1") != 0) {
		warn("usb %s: authorized", port);
		return (-1);
	}
	if (sys_usb_ifaces_let(sysroot, port, want, &net) != 0) {
		warnx("usb %s: its interfaces not let in: put out again",
		    port);
		(void)sys_put(path, "0");
		return (-1);
	}
	return (0);
}

/*
 * Whether port's device, of the classes have, has a record (f->recorded)
 * with exactly those classes: 1; 0 for no record; -1 for one of other
 * classes, which gives it nothing.
 */
static int
usb_recorded(struct usb_floor *f, const char *sysroot, const char *port,
    const uint8_t have[SYS_USB_SET])
{
	uint8_t	rec[SYS_USB_SET];

	if (f->recorded == NULL || f->recorded(sysroot, port, rec) != 0)
		return (0);
	return (memcmp(rec, have, sizeof(rec)) == 0 ? 1 : -1);
}

/* Whether every class have holds is one want holds. */
static int
usb_within(const uint8_t have[SYS_USB_SET], const uint8_t want[SYS_USB_SET])
{
	size_t	i;

	for (i = 0; i < SYS_USB_SET; i++)
		if ((have[i] & ~want[i]) != 0)
			return (0);
	return (1);
}

enum usb_why
usb_floor_admit(struct usb_floor *f, const char *sysroot, const char *port)
{
	uint8_t		have[SYS_USB_SET], want[SYS_USB_SET];
	enum usb_why	why;
	int		recd;

	if (!sys_usb_port_ok(port) || sys_usb_classes(sysroot, port,
	    have) != 0)
		return (USB_HELD);
	memset(want, 0, sizeof(want));
	recd = usb_recorded(f, sysroot, port, have);
	if (usb_inside(sysroot, port)) {
		memset(want, 0xff, sizeof(want));
		why = USB_INSIDE;
	} else if (recd > 0) {
		memcpy(want, have, sizeof(want));
		why = USB_RECORDED;
	} else if (recd < 0) {
		/* Held whole; but a keyboard with none kept, so one types. */
		warnx("usb %s: its classes are not its record's: held", port);
		if (!SYS_USB_HAS(have, SYS_USB_HID) ||
		    usb_floor_keyboard(f, sysroot))
			return (USB_HELD);
		SYS_USB_ADD(want, SYS_USB_HID);
		why = USB_FIRST;
	} else if (SYS_USB_HAS(have, SYS_USB_HUB)) {
		SYS_USB_ADD(want, SYS_USB_HUB);
		why = USB_HUB;
	} else if (f->settle && (SYS_USB_HAS(have, SYS_USB_HID) ||
	    SYS_USB_HAS(have, SYS_USB_DISK))) {
		SYS_USB_ADD(want, SYS_USB_HID);
		/* XXX: every disk there, not the boot disk alone. */
		SYS_USB_ADD(want, SYS_USB_DISK);
		why = USB_SETTLE;
	} else if (SYS_USB_HAS(have, SYS_USB_HID) && floor_find(f, sysroot,
	    port) >= 0) {
		SYS_USB_ADD(want, SYS_USB_HID);
		why = USB_FLOOR;
	} else if (SYS_USB_HAS(have, SYS_USB_HID) &&
	    !usb_floor_keyboard(f, sysroot)) {
		SYS_USB_ADD(want, SYS_USB_HID);
		why = USB_FIRST;
	} else if (SYS_USB_HAS(have, SYS_USB_HID) && f->late) {
		SYS_USB_ADD(want, SYS_USB_HID);
		why = USB_LATE;
	} else
		return (USB_HELD);
	/* Held or not, before it is let in; not held, it binds whole. */
	f->held = usb_hold(sysroot) == 0;
	if ((!f->held && !usb_within(have, want)) ||
	    usb_let(sysroot, port, want) != 0)
		return (USB_HELD);
	if (SYS_USB_HAS(have, SYS_USB_HID) && (f->settle ||
	    why == USB_FIRST))
		floor_add(f, sysroot, port);
	return (why);
}

int
usb_floor_scan(struct usb_floor *f, const char *sysroot, const char *who)
{
	struct dirent	*de;
	DIR		*d;
	char		 dir[PATH_MAX], v[4];
	enum usb_why	 why;
	int		 n = 0;

	f->held = usb_hold(sysroot) == 0;
	if (snprintf(dir, sizeof(dir), "%s/bus/usb/devices", sysroot) >=
	    (int)sizeof(dir) || (d = opendir(dir)) == NULL)
		return (-1);
	while ((de = readdir(d)) != NULL) {
		if (!sys_usb_port_ok(de->d_name) || snprintf(dir, sizeof(dir),
		    "%s/bus/usb/devices/%s", sysroot, de->d_name) >=
		    (int)sizeof(dir) || sys_line(dir, "authorized", v,
		    sizeof(v)) != 0)
			continue;
		/* One the kernel let in is inside: its interfaces too. */
		if (strcmp(v, "0") != 0 && !usb_inside(sysroot, de->d_name))
			continue;
		if ((why = usb_floor_admit(f, sysroot, de->d_name)) !=
		    USB_HELD && strcmp(v, "0") == 0) {
			warnx("%s: usb %s: %s: let in", who, de->d_name,
			    usb_why_words(why));
			n++;
		}
	}
	(void)closedir(d);
	return (f->held ? n : -1);
}

/*
 * The device name names under sysroot (/sys): an input node's sysname
 * ("event" and digits) or a USB device's port.  Its directory into ev
 * (evlen bytes), the USB device's that holds it into dev (devlen; "" for
 * an input of no USB device), and the length of devices' path into
 * *toplen.  0, 1 when name is neither or lies outside devices, -1 when
 * unreadable or a path does not fit.
 */
static int
usb_dir(const char *sysroot, const char *name, char *ev, size_t evlen,
    char *dev, size_t devlen, size_t *toplen)
{
	char	path[PATH_MAX], top[PATH_MAX], real[PATH_MAX], *p;
	int	r, port;

	port = sys_usb_port_ok(name);
	if (!port && (strncmp(name, "event", 5) != 0 || name[5] == '\0' ||
	    strspn(name + 5, "0123456789") != strlen(name + 5) ||
	    strlen(name + 5) > 9))
		return (1);
	r = snprintf(path, sizeof(path), "%s/devices", sysroot);
	if (r < 0 || (size_t)r >= sizeof(path) || realpath(path, top) == NULL)
		return (-1);
	*toplen = strlen(top);
	r = snprintf(path, sizeof(path), port ? "%s/bus/usb/devices/%s" :
	    "%s/class/input/%s", sysroot, name);
	if (r < 0 || (size_t)r >= sizeof(path) || realpath(path, real) ==
	    NULL || strlcpy(ev, real, evlen) >= evlen ||
	    strlcpy(dev, real, devlen) >= devlen)
		return (-1);
	if (strncmp(ev, top, *toplen) != 0 || ev[*toplen] != '/')
		return (1);
	while (dev[0] != '\0') {
		r = snprintf(path, sizeof(path), "%s/idVendor", dev);
		if (r >= 0 && (size_t)r < sizeof(path) &&
		    access(path, F_OK) == 0)
			break;
		if (port)
			return (1);	/* a port is the device itself */
		p = strrchr(dev, '/');
		*p = '\0';
		if (strlen(dev) <= *toplen)
			dev[0] = '\0';		/* devices reached: not USB */
	}
	return (0);
}

const char *
usb_floor_kept(struct usb_floor *f, const char *sysroot, const char *name)
{
	char		 ev[PATH_MAX], dev[PATH_MAX], bus[8];
	uint8_t		 have[SYS_USB_SET];
	const char	*port;
	size_t		 toplen;

	if (usb_dir(sysroot, name, ev, sizeof(ev), dev, sizeof(dev),
	    &toplen) != 0)
		return (NULL);
	if (dev[0] == '\0')
		return (strncmp(ev + toplen, "/virtual/", 9) != 0 ?
		    "not on USB" : NULL);
	if (!sys_usb_port_ok(name) && (sys_line(ev, "device/id/bustype", bus,
	    sizeof(bus)) != 0 || strcmp(bus, USB_BUS_USB) != 0))
		return (NULL);
	port = strrchr(dev, '/') + 1;
	if (usb_inside(sysroot, port))
		return ("inside");
	if (sys_usb_classes(sysroot, port, have) == 0 &&
	    usb_recorded(f, sysroot, port, have) > 0)
		return ("recorded");
	if (floor_find(f, sysroot, port) >= 0)
		return ("the floor");
	return (NULL);
}

/* Whether the input at dir types letters: its key bits ENTER and A. */
static int
usb_types(const char *dir)
{
	char			 v[1024], *w;
	unsigned long long	 k;

	if (sys_line(dir, "device/capabilities/key", v, sizeof(v)) != 0 ||
	    (w = strrchr(v, ' ')) == NULL)
		w = v;
	else
		w++;
	k = strtoull(w, NULL, 16);
	return ((k >> USB_KEY_ENTER & 1) && (k >> USB_KEY_A & 1));
}

int
usb_floor_keyboard(struct usb_floor *f, const char *sysroot)
{
	struct dirent	*de;
	DIR		*d;
	char		 dir[PATH_MAX];
	int		 found = 0;

	if (snprintf(dir, sizeof(dir), "%s/class/input", sysroot) >=
	    (int)sizeof(dir) || (d = opendir(dir)) == NULL)
		return (0);
	while (!found && (de = readdir(d)) != NULL) {
		if (strncmp(de->d_name, "event", 5) != 0 ||
		    snprintf(dir, sizeof(dir), "%s/class/input/%s", sysroot,
		    de->d_name) >= (int)sizeof(dir))
			continue;
		found = usb_types(dir) && usb_floor_kept(f, sysroot,
		    de->d_name) != NULL;
	}
	(void)closedir(d);
	return (found);
}

int
usb_floor_let(struct usb_floor *f, const char *sysroot, const char *port,
    const uint8_t cls[SYS_USB_SET])
{
	f->held = usb_hold(sysroot) == 0;
	return (usb_let(sysroot, port, cls));
}
