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

#ifndef _SESSION_USB_FLOOR_H_
#define _SESSION_USB_FLOOR_H_

/*
 * usb_floor -- which USB devices a box lets in, and which inputs it
 * keeps, the one rule of the installed box's monitor and of the install
 * stick's (swmtool floor).  The kernel holds every USB device not on a
 * port inside the machine (usbcore.authorized_default=2 on the signed
 * command line); this lets one in, interface by interface, under
 * sysroot (/sys), so a fake tree in a test reads the same.
 */

#include <stddef.h>
#include <stdint.h>

#include "lib/libbus/bus_msg.h"		/* struct bus_dev_usb */
#include "lib/libsession/sysfs.h"	/* SYS_USB_SET */

/*
 * A USB device's identity: what it is (tag), where (a port, or ""), its
 * ids, its class and its strings, SHA-256, each with its NUL; no
 * firmware version, which an update moves.  Its two ids beside it, as
 * the record has them (four hex digits, NUL'd).
 */
#define USB_ID_LEN	32
#define USB_ID_HEX	8
struct usb_ident {
	uint8_t	id[USB_ID_LEN];
	char	vendor[USB_ID_HEX];
	char	product[USB_ID_HEX];
};
void	usb_ident(const struct bus_dev_usb *u, const char *tag,
	    const char *where, struct usb_ident *r);

/*
 * A record's identity of u (tag "usb", the dom0's, or "devvm"): its port
 * in it only when it has no serial, so one with a serial is itself in
 * any port.  F7 keys dev.vm's answers on it too: one device, one answer.
 */
void	usb_rec_ident(const struct bus_dev_usb *u, const char *tag,
	    struct usb_ident *r);

/*
 * The monitor's read of the USB device at port (sys_usb_dev), its
 * strings only while they read without its lock waiting
 * (sys_usb_strings_safe): a BadUSB that stretches a probe never stops
 * the monitor.  0, 1 not read now (asked again), -1 none.
 * usb_dev_listed: the same, only when a list of n identities (the
 * first at first, each stride bytes on) has its vendor and product, so
 * a stranger's strings are never read: -1 too when none has.
 */
int	usb_dev_read(const char *sysroot, const char *port,
	    struct bus_dev_usb *u);
int	usb_dev_listed(const char *sysroot, const char *port,
	    const struct usb_ident *first, size_t n, size_t stride,
	    struct bus_dev_usb *u);

/*
 * The floor: the keyboards and pointers the box let in by the floor's
 * rule (kb), by their identity with their port in it, so each is let in
 * again when it comes again in that port -- a replug, a wake that lost
 * its power, a VT's return.  kbany: each one's identity with no port,
 * so one like it in another port (a copy of it, or the keyboard moved)
 * is held, its port in moved till the caller says so (ALERT_USB_MOVED)
 * and clears it; the first keyboard's rule still lets it in when no
 * keyboard is kept.  RAM alone: each boot's floor is its own.
 * settle: the boot's settle is on.  recorded: whether the device at port
 * has an owner's record (the monitor's, 0 for yes, the classes it was
 * let in with into cls), or NULL for none (the stick).  late: a
 * keyboard plugged in after the settle is let in, its HID interfaces,
 * not onto the floor (allow_hotplug).  nic: the install stick's rule: a
 * device whose classes are a network adapter's alone (CDC's, a
 * vendor's) is let in whole, at any time, and put out again when it
 * gives no network link: the stick fetches over it.  nolink: the ports
 * of those put out, nl of them, each with its plug's devnum, so one is
 * tried once a plug, not at each scan.  held:
 * each root hub holds its devices' interfaces at their coming, as the
 * last scan found it.  boot: whether the boot disk is known
 * (usb_floor_boot), its USB device's port boot_port ("" for a disk
 * inside: no USB device's) and that plug's devnum, boot_devnum.  disk:
 * the devices whose disk interfaces the settle let in while it was not
 * known, nd of them; two: more than one disk carries the boot disk's
 * name, so the settle lets in no other disk while it is not known.
 * again: the next scan judges again each device let in in part (its
 * records opened since), then clears it.
 */
#define USB_FLOOR_MAX	64
enum usb_boot {
	USB_BOOT_UNKNOWN,	/* not yet: the settle lets each disk in */
	USB_BOOT_FOUND,		/* boot_port's alone */
	USB_BOOT_NONE		/* none named, or not found: no disk */
};
struct usb_floor {
	int			 settle;
	int			 late;
	int			 nic;
	size_t			 nl;
	struct {
		char			 port[SYS_USB_PORT];
		unsigned long long	 devnum;
	}			 nolink[USB_FLOOR_MAX];
	int			 held;
	int			 again;
	int			(*recorded)(const char *, const char *,
				    uint8_t cls[SYS_USB_SET]);
	size_t			 n;
	struct usb_ident	 kb[USB_FLOOR_MAX];	/* in its port */
	uint8_t			 kbany[USB_FLOOR_MAX][USB_ID_LEN];
	char			 moved[SYS_USB_PORT];
	enum usb_boot		 boot;
	int			 two;
	char			 boot_port[SYS_USB_PORT];
	unsigned long long	 boot_devnum;
	size_t			 nd;
	char			 disk[USB_FLOOR_MAX][SYS_USB_PORT];
};

/*
 * The boot disk known: found, its directory under sysroot's devices
 * (dir: a block device's, or any below its USB device), or none
 * (dir NULL).  Each disk the settle let in that is not its USB device
 * has its disk interfaces held again, said; one that has no keyboard on
 * it is put out whole; one recorded, or gone, is left.  The settle lets
 * in no other disk from then on, nor the boot disk's port's after a
 * replug.  Once: a floor whose boot is known keeps it.  0, or -1 when a
 * disk stays in (its write failed).
 */
int	usb_floor_boot(struct usb_floor *, const char *sysroot,
	    const char *dir);

/* port's device's number on its bus, each plug's own: 0 when unread. */
unsigned long long	usb_devnum(const char *sysroot, const char *port);

/* The device at port put out whole: authorized 0.  0, or -1. */
int	usb_floor_out(const char *sysroot, const char *port);

/*
 * Why a device was let in, or USB_HELD.  usb_why_words: a word or two
 * for the log.
 */
enum usb_why {
	USB_HELD,
	USB_INSIDE,		/* on a port inside the machine: whole */
	USB_RECORDED,		/* the owner's record: whole */
	USB_HUB,		/* its hub interfaces, at any time */
	USB_FLOOR,		/* the floor's keyboard come again: HID */
	USB_SETTLE,		/* in the boot's settle: HID and disk */
	USB_FIRST,		/* no keyboard kept: HID, the first one */
	USB_LATE,		/* allow_hotplug: HID, a late keyboard */
	USB_NIC			/* the stick: a network adapter, whole */
};
const char	*usb_why_words(enum usb_why);

/*
 * The USB device at port judged and let in or held, interface by
 * interface:
 *   on a port inside     whole
 *   recorded             the classes of its record, when it has exactly
 *                        those; another class or one fewer: held whole,
 *                        but its HID interfaces with no keyboard kept
 *   a hub                its hub interfaces, at any time
 *   on the floor         its HID interfaces
 *   in the settle        its HID interfaces, onto the floor, and its
 *                        disk ones while the boot disk is not known or
 *                        it is the boot disk's device
 *   no keyboard kept     its HID interfaces, onto the floor: the first
 *                        keyboard that comes to a box with none
 *   late                 its HID interfaces, not onto the floor
 *   nic                  a network adapter's classes alone: whole, put
 *                        out again when it gives no network link, and
 *                        then held until it is plugged in again
 *   any other            held, unauthorized, for an approval
 * A HID device the settle let in, or the first, goes onto the floor.
 * When the hold fails, a
 * device is let in only if every class it has is one it may have.
 * Before a device is let in, each root hub is held.  Why it was let in,
 * or USB_HELD.
 */
enum usb_why	usb_floor_admit(struct usb_floor *, const char *sysroot,
		    const char *port);

/*
 * Each root hub's devices held at their coming, then each USB device
 * there judged (usb_floor_admit): one not authorized, and one the kernel
 * let in from a port inside the machine, whose interfaces the hold may
 * keep out.  Each let in said with who ("monitor", "swmtool").  The
 * number let in, or -1 when the hold failed or usbcore's default is not
 * the inside devices alone (2): devices bind with no approval.
 */
int	usb_floor_scan(struct usb_floor *, const char *sysroot,
	    const char *who);

/*
 * The device at port let in, its interfaces of cls's classes, each root
 * hub held first: an owner's ACCEPT.  0, or -1 (said).
 */
int	usb_floor_let(struct usb_floor *, const char *sysroot,
	    const char *port, const uint8_t cls[SYS_USB_SET]);

/*
 * Whether port's device is the machine's own, never put out by an
 * owner's REMOVE: on a port inside, or the boot disk's USB device.
 */
int	usb_floor_fixed(const struct usb_floor *, const char *sysroot,
	    const char *port);

/* port's device taken off the floor (an owner's REMOVE). */
void	usb_floor_drop(struct usb_floor *, const char *sysroot,
	    const char *port);

/*
 * The device name names under sysroot, an input node's sysname ("event"
 * and digits) or a USB device's port, judged kept -- its input the
 * box's own: an input on no USB device that is no program's (i8042,
 * i2c-hid, the lid: not under devices/virtual); one on USB whose bustype
 * is USB's (a keyboard behind a Bluetooth adapter is not that adapter)
 * and whose device is inside, recorded or on the floor.  Why, or NULL.
 */
const char	*usb_floor_kept(struct usb_floor *, const char *sysroot,
		    const char *name);

/*
 * Whether a kept keyboard is there (an input that types letters, kept):
 * 1 or 0.
 */
int	usb_floor_keyboard(struct usb_floor *, const char *sysroot);

#endif /* _SESSION_USB_FLOOR_H_ */
