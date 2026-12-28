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
		"the first keyboard", "a keyboard after boot",
		"a network adapter" };

	return ((size_t)w < sizeof(words) / sizeof(words[0]) ? words[w] :
	    "held");
}

void
usb_rec_ident(const struct bus_dev_usb *u, const char *tag,
    struct usb_ident *r)
{
	usb_ident(u, tag, u->str[BUS_DEV_SERIAL][0] == '\0' ? u->port : "",
	    r);
}

int
usb_dev_read(const char *sysroot, const char *port, struct bus_dev_usb *u)
{
	if (!sys_usb_strings_safe(sysroot, port))
		return (1);
	return (sys_usb_dev(sysroot, port, u) == 0 ? 0 : -1);
}

int
usb_dev_listed(const char *sysroot, const char *port,
    const struct usb_ident *first, size_t n, size_t stride,
    struct bus_dev_usb *u)
{
	const struct usb_ident	*id;
	char			 dir[PATH_MAX], v[2][USB_ID_HEX];
	size_t			 i;

	if (n == 0 || !sys_usb_port_ok(port) || snprintf(dir, sizeof(dir),
	    "%s/bus/usb/devices/%s", sysroot, port) >= (int)sizeof(dir) ||
	    sys_line(dir, "idVendor", v[0], sizeof(v[0])) != 0 ||
	    sys_line(dir, "idProduct", v[1], sizeof(v[1])) != 0)
		return (-1);
	/* Its strings read only when the list has its ids: no lock else. */
	for (i = 0; i < n; i++) {
		id = (const struct usb_ident *)(const void *)
		    ((const char *)first + i * stride);
		if (strcmp(id->vendor, v[0]) == 0 &&
		    strcmp(id->product, v[1]) == 0)
			return (usb_dev_read(sysroot, port, u));
	}
	return (-1);
}

/*
 * The floor's index of the device at port, in its own port (any 0), or
 * in any (any 1: a boot keyboard's copy, or the keyboard moved), or -1
 * for none.
 */
static int
floor_find(const struct usb_floor *f, const char *sysroot, const char *port,
    int any)
{
	struct bus_dev_usb	u;
	struct usb_ident	r;
	size_t			i;

	if (usb_dev_listed(sysroot, port, f->kb, f->n, sizeof(f->kb[0]),
	    &u) != 0)
		return (-1);
	usb_ident(&u, "floor", any ? "" : port, &r);
	for (i = 0; i < f->n; i++)
		if (memcmp(any ? f->kbany[i] : f->kb[i].id, r.id,
		    USB_ID_LEN) == 0)
			return ((int)i);
	return (-1);
}

/*
 * The device at port, u as read before it was let in, onto the floor
 * once, in its port, said when it has no room.
 */
static void
floor_add(struct usb_floor *f, const char *port, const struct bus_dev_usb *u)
{
	struct usb_ident	r, any;
	size_t			i;

	usb_ident(u, "floor", port, &r);
	usb_ident(u, "floor", "", &any);
	for (i = 0; i < f->n; i++)
		if (memcmp(f->kb[i].id, r.id, USB_ID_LEN) == 0)
			return;
	if (f->n == USB_FLOOR_MAX) {
		warnx("usb %s: the floor has no room", port);
		return;
	}
	memcpy(f->kbany[f->n], any.id, USB_ID_LEN);
	f->kb[f->n++] = r;
}

void
usb_floor_drop(struct usb_floor *f, const char *sysroot, const char *port)
{
	int	i;

	if ((i = floor_find(f, sysroot, port, 0)) >= 0) {
		f->kb[i] = f->kb[--f->n];
		memcpy(f->kbany[i], f->kbany[f->n], USB_ID_LEN);
	}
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

int
usb_floor_fixed(const struct usb_floor *f, const char *sysroot,
    const char *port)
{
	return (usb_inside(sysroot, port) || (f->boot == USB_BOOT_FOUND &&
	    f->boot_port[0] != '\0' && strcmp(f->boot_port, port) == 0));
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
 * again, whole.  nic: it is to be a network adapter (the stick's), put
 * out again when no interface of it gave a network link.  0, or -1
 * (said).
 */
static int
usb_let(const char *sysroot, const char *port,
    const uint8_t want[SYS_USB_SET], int nic)
{
	char	path[PATH_MAX];
	int	net = 0;

	if (snprintf(path, sizeof(path), "%s/bus/usb/devices/%s/authorized",
	    sysroot, port) >= (int)sizeof(path) || sys_put(path, "1") != 0) {
		warn("usb %s: authorized", port);
		return (-1);
	}
	/* Its record's or the floor's classes, all of them. */
	if (sys_usb_ifaces_let(sysroot, port, want, nic ? &net : NULL) != 0) {
		warnx("usb %s: its interfaces not let in: put out again",
		    port);
		(void)usb_floor_out(sysroot, port);
		return (-1);
	}
	if (nic && !net) {
		warnx("usb %s: no network link: held", port);
		(void)usb_floor_out(sysroot, port);
		return (-1);
	}
	return (0);
}

int
usb_floor_out(const char *sysroot, const char *port)
{
	char	path[PATH_MAX];

	return (snprintf(path, sizeof(path), "%s/bus/usb/devices/%s/"
	    "authorized", sysroot, port) >= (int)sizeof(path) ||
	    sys_put(path, "0") != 0 ? -1 : 0);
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

/*
 * Whether have holds a class, and every class it holds is a network
 * adapter's: CDC's control and data, a vendor's (r8152's, ax88179's).
 */
static int
usb_nic_only(const uint8_t have[SYS_USB_SET])
{
	uint8_t	nic[SYS_USB_SET];
	size_t	i;

	memset(nic, 0, sizeof(nic));
	SYS_USB_ADD(nic, SYS_USB_CDC);
	SYS_USB_ADD(nic, SYS_USB_CDC_DATA);
	SYS_USB_ADD(nic, SYS_USB_VENDOR);
	for (i = 0; i < SYS_USB_SET; i++)
		if (have[i] != 0)
			return (usb_within(have, nic));
	return (0);
}

/* port's index in the settle's disks, or -1. */
static int
usb_disk_find(const struct usb_floor *f, const char *port)
{
	size_t	i;

	for (i = 0; i < f->nd; i++)
		if (strcmp(f->disk[i], port) == 0)
			return ((int)i);
	return (-1);
}

/*
 * dev, a directory under devices (top its first toplen bytes), up to the
 * USB device that holds it: the first with an idVendor, or "" with
 * devices reached (not USB).  self: dev is to be that device, 1 if it is
 * not.  0.
 */
static int
usb_up(char *dev, size_t toplen, int self)
{
	char	path[PATH_MAX], *p;
	int	r;

	while (dev[0] != '\0') {
		r = snprintf(path, sizeof(path), "%s/idVendor", dev);
		if (r >= 0 && (size_t)r < sizeof(path) &&
		    access(path, F_OK) == 0)
			return (0);
		if (self || (p = strrchr(dev, '/')) == NULL)
			return (1);
		*p = '\0';
		if (strlen(dev) <= toplen)
			dev[0] = '\0';		/* devices reached: not USB */
	}
	return (0);
}

unsigned long long
usb_devnum(const char *sysroot, const char *port)
{
	char	dir[PATH_MAX];

	return (snprintf(dir, sizeof(dir), "%s/bus/usb/devices/%s", sysroot,
	    port) >= (int)sizeof(dir) ? 0 : sys_num(dir, "devnum", 0));
}

/* port's index in nolink, or -1. */
static int
usb_nolink_find(const struct usb_floor *f, const char *port)
{
	size_t	i;

	for (i = 0; i < f->nl; i++)
		if (strcmp(f->nolink[i].port, port) == 0)
			return ((int)i);
	return (-1);
}

/* Whether port's device, this same plug, was tried and gave no link. */
static int
usb_nolink(const struct usb_floor *f, const char *sysroot, const char *port)
{
	int	i;

	return ((i = usb_nolink_find(f, port)) >= 0 &&
	    f->nolink[i].devnum == usb_devnum(sysroot, port));
}

/*
 * port's device, this plug, tried: it gave no link.  One whose devnum
 * does not read, or with no room, is tried again at the next scan.
 */
static void
usb_nolink_add(struct usb_floor *f, const char *sysroot, const char *port)
{
	unsigned long long	devnum;
	int			i;

	if ((devnum = usb_devnum(sysroot, port)) == 0)
		return;
	if ((i = usb_nolink_find(f, port)) < 0) {
		if (f->nl == USB_FLOOR_MAX)
			return;
		i = (int)f->nl++;
		(void)strlcpy(f->nolink[i].port, port,
		    sizeof(f->nolink[i].port));
	}
	f->nolink[i].devnum = devnum;
}

/*
 * Whether the settle may let in port's disk interfaces: the boot disk
 * not yet known, with room to hold it again once it is (none: no), and
 * no two disks with its name (then only one let in already), or the
 * boot disk's device, the same plug.
 */
static int
usb_boot_may(const struct usb_floor *f, const char *sysroot,
    const char *port)
{
	if (f->boot == USB_BOOT_FOUND)
		return (f->boot_port[0] != '\0' &&
		    strcmp(f->boot_port, port) == 0 &&
		    usb_devnum(sysroot, port) == f->boot_devnum);
	return (f->boot == USB_BOOT_UNKNOWN && ((!f->two &&
	    f->nd < USB_FLOOR_MAX) || usb_disk_find(f, port) >= 0));
}

/*
 * The disk interfaces of port's device held again, a disk the settle let
 * in that is not the boot disk: its interfaces of that class, or, with no
 * keyboard on it, the device whole.  One with a record is its own; one
 * gone is nothing to hold.  0, or -1 when it stays in (said).
 */
static int
usb_disk_hold(struct usb_floor *f, const char *sysroot, const char *port)
{
	uint8_t	have[SYS_USB_SET], disk[SYS_USB_SET];
	char	dir[PATH_MAX];

	if (snprintf(dir, sizeof(dir), "%s/bus/usb/devices/%s", sysroot,
	    port) >= (int)sizeof(dir) || access(dir, F_OK) != 0)
		return (0);
	if (sys_usb_classes(sysroot, port, have) != 0)
		memset(have, 0, sizeof(have));
	else if (usb_recorded(f, sysroot, port, have) > 0)
		return (0);
	memset(disk, 0, sizeof(disk));
	SYS_USB_ADD(disk, SYS_USB_DISK);
	if (SYS_USB_HAS(have, SYS_USB_HID) &&
	    sys_usb_ifaces_hold(sysroot, port, disk) == 0) {
		warnx("usb %s: a disk, not the boot disk: its disk held",
		    port);
		return (0);
	}
	if (usb_floor_out(sysroot, port) != 0) {
		warnx("usb %s: a disk, not the boot disk: NOT held", port);
		return (-1);
	}
	warnx("usb %s: a disk, not the boot disk: held", port);
	return (0);
}

int
usb_floor_boot(struct usb_floor *f, const char *sysroot, const char *dir)
{
	char	path[PATH_MAX], top[PATH_MAX], dev[PATH_MAX], *p;
	size_t	i, n;
	int	rv = 0;

	if (f->boot != USB_BOOT_UNKNOWN)
		return (0);
	f->boot = USB_BOOT_NONE;
	f->boot_port[0] = '\0';
	f->boot_devnum = 0;
	/* Up from dir to its USB device, if it has one, below devices. */
	if (dir != NULL && snprintf(path, sizeof(path), "%s/devices",
	    sysroot) < (int)sizeof(path) && realpath(path, top) != NULL &&
	    realpath(dir, dev) != NULL) {
		n = strlen(top);
		if (strncmp(dev, top, n) == 0 && dev[n] == '/' &&
		    usb_up(dev, n, 0) == 0) {
			f->boot = USB_BOOT_FOUND;
			p = strrchr(dev, '/');
			/* Under a USB device's port, or inside: "". */
			if (p != NULL && sys_usb_port_ok(p + 1)) {
				(void)strlcpy(f->boot_port, p + 1,
				    sizeof(f->boot_port));
				f->boot_devnum = usb_devnum(sysroot, p + 1);
			}
		}
	}
	warnx("usb: the boot disk: %s%s", f->boot == USB_BOOT_NONE ?
	    "none, no USB disk let in" : f->boot_port[0] == '\0' ?
	    "inside, no USB disk let in" : "on usb ", f->boot_port);
	for (i = 0; i < f->nd; i++)
		if (strcmp(f->disk[i], f->boot_port) != 0 &&
		    usb_disk_hold(f, sysroot, f->disk[i]) != 0)
			rv = -1;
	f->nd = 0;
	return (rv);
}

enum usb_why
usb_floor_admit(struct usb_floor *f, const char *sysroot, const char *port)
{
	struct bus_dev_usb	u;
	uint8_t			have[SYS_USB_SET], want[SYS_USB_SET];
	enum usb_why		why;
	int			recd, disk, onto;

	if (!sys_usb_port_ok(port) || sys_usb_classes(sysroot, port,
	    have) != 0)
		return (USB_HELD);
	memset(want, 0, sizeof(want));
	recd = usb_recorded(f, sysroot, port, have);
	disk = f->settle && SYS_USB_HAS(have, SYS_USB_DISK) &&
	    usb_boot_may(f, sysroot, port);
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
	    (SYS_USB_HAS(have, SYS_USB_DISK) && disk))) {
		SYS_USB_ADD(want, SYS_USB_HID);
		if (disk)
			SYS_USB_ADD(want, SYS_USB_DISK);
		why = USB_SETTLE;
	} else if (SYS_USB_HAS(have, SYS_USB_HID) && floor_find(f, sysroot,
	    port, 0) >= 0) {
		SYS_USB_ADD(want, SYS_USB_HID);
		why = USB_FLOOR;
	} else if (SYS_USB_HAS(have, SYS_USB_HID) &&
	    !usb_floor_keyboard(f, sysroot)) {
		SYS_USB_ADD(want, SYS_USB_HID);
		why = USB_FIRST;
	} else if (SYS_USB_HAS(have, SYS_USB_HID) && f->late) {
		SYS_USB_ADD(want, SYS_USB_HID);
		why = USB_LATE;
	} else if (f->nic && usb_nic_only(have) &&
	    !usb_nolink(f, sysroot, port)) {
		memcpy(want, have, sizeof(want));
		why = USB_NIC;
	} else {
		/* A boot keyboard's ids and strings on another port: said. */
		if (SYS_USB_HAS(have, SYS_USB_HID) &&
		    floor_find(f, sysroot, port, 1) >= 0) {
			warnx("usb %s: like the boot keyboard, on another "
			    "port: held", port);
			(void)strlcpy(f->moved, port, sizeof(f->moved));
		}
		return (USB_HELD);
	}
	/*
	 * A keyboard onto the floor read before it is let in: its strings
	 * read now, its probe not begun (usb_dev_read).
	 */
	onto = SYS_USB_HAS(have, SYS_USB_HID) && (f->settle ||
	    why == USB_FIRST) && usb_dev_read(sysroot, port, &u) == 0;
	/* Held or not, before it is let in; not held, it binds whole. */
	f->held = usb_hold(sysroot) == 0;
	if ((!f->held && !usb_within(have, want)) ||
	    usb_let(sysroot, port, want, why == USB_NIC) != 0) {
		if (why == USB_NIC)
			usb_nolink_add(f, sysroot, port);
		return (USB_HELD);
	}
	if (onto)
		floor_add(f, port, &u);
	if (why == USB_SETTLE && SYS_USB_HAS(have, SYS_USB_DISK) &&
	    SYS_USB_HAS(want, SYS_USB_DISK) &&
	    f->boot == USB_BOOT_UNKNOWN && usb_disk_find(f, port) < 0)
		(void)strlcpy(f->disk[f->nd++], port, sizeof(f->disk[0]));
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
		/*
		 * One the kernel let in is inside: its interfaces too.  With
		 * again, one let in in part is judged again: its record
		 * opened since an interface of it was held (usb_floor_boot).
		 */
		if (strcmp(v, "0") != 0 && !usb_inside(sysroot, de->d_name) &&
		    (!f->again || !sys_usb_part(sysroot, de->d_name)))
			continue;
		if ((why = usb_floor_admit(f, sysroot, de->d_name)) !=
		    USB_HELD && strcmp(v, "0") == 0) {
			warnx("%s: usb %s: %s: let in", who, de->d_name,
			    usb_why_words(why));
			n++;
		}
	}
	(void)closedir(d);
	f->again = 0;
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
	char	path[PATH_MAX], top[PATH_MAX], real[PATH_MAX];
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
	/* A port is the device itself. */
	return (usb_up(dev, *toplen, port));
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
	if (floor_find(f, sysroot, port, 0) >= 0)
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
	(void)f;
	/*
	 * An ACCEPT's classes are all the device has (device_accept), so
	 * one that binds whole, its hub not held, binds those alone.
	 */
	(void)usb_hold(sysroot);
	return (usb_let(sysroot, port, cls, 0));
}
