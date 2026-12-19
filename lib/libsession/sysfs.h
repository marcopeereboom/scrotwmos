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
 * sysfs -- reading sysfs: the files the kernel writes one value to, read
 * under a directory a caller names, so a fake tree in a test reads the
 * same.  Reads only.
 */

#ifndef _SYSFS_H_
#define _SYSFS_H_

#include <sys/types.h>

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

/*
 * A sysfs file's first line under dir, its newline cut, into buf (empty
 * when there is none): 0, or -1.
 */
int	sys_line(const char *dir, const char *file, char *buf, size_t len);

/*
 * sys_line's line as words a screen may show (a disk's model): its
 * trailing spaces cut, each byte not printable ASCII a '?'.  0, or -1.
 */
int	sys_text(const char *dir, const char *file, char *buf, size_t len);

/*
 * A sysfs file's number under dir, decimal as the kernel prints them:
 * def when there is no file, or no number in it.
 */
unsigned long long	sys_num(const char *dir, const char *file,
			    unsigned long long def);

/* The last part of the symlink path's target into buf: 0, or -1. */
int	sys_link_base(const char *path, char *buf, size_t len);
/*
 * value written whole to path, a control file (sysfs, procfs, cgroupfs),
 * in one write: 0, or -1 with errno (ENOENT: no such file).
 */
int	sys_put(const char *path, const char *value);

/*
 * The value of key in dir/uevent, one KEY=value a line, into buf: 0, or
 * -1 (no file, no such key, or a value longer than len - 1).
 */
int	sys_uevent(const char *dir, const char *key, char *buf, size_t len);

/*
 * The value of key in a netlink uevent, n bytes at buf: its KEY=value
 * fields, NUL-separated after the "action@devpath" header.  "" when it
 * has none (a last field with no NUL is none).
 */
const char	*sys_uevent_field(const char *buf, size_t n, const char *key);

/*
 * The disk of the block device sysroot/name (a /sys/class/block entry):
 * the directory its device sits in, resolved, into out (PATH_MAX).  A
 * partition's is its disk's own directory, so the partitions of one
 * disk have one, and those of two disks two.  0, or -1.
 */
int	sys_disk_of(const char *sysroot, const char *name, char *out);

/*
 * The block device maj:min's name ("sdb", "sdb1", "dm-0") into out, the
 * last part of its /sys/dev/block link, while it is there.  0, or -1
 * (none, or it does not fit, out "").
 */
int	sys_block_name(unsigned int maj, unsigned int min, char *out,
	    size_t len);

/*
 * The block device maj:min followed down through device-mapper to what
 * it sits on, its name into out: a mapping's one slave, or of a join's
 * (swmdata over its disks) its one partition.  0,
 * or -1 (not named, a chain past SYS_MAP_DEPTH, a join of no partition
 * or of two).
 */
#define SYS_MAP_DEPTH		4
int	sys_under(unsigned int maj, unsigned int min, char *out, size_t len);

/*
 * 1 when name is a node the kernel makes of its own, not a disk: loop,
 * ram, zram, device-mapper, md, nbd, an optical drive (sr), a floppy
 * (fd); else 0.
 */
int	sys_not_disk(const char *name);

/*
 * 1 when sysroot/name (a /sys/class/block entry) is a whole disk: not a
 * partition, and a disk's or a loop's (a test's disk), not a node
 * sys_not_disk names.  Else 0.
 */
int	sys_whole_disk(const char *sysroot, const char *name);

/*
 * The whole disks under the file system fd is on, each disk's
 * /sys/class/block directory resolved (sys_disk_of's), into
 * out[0..max): *n of them.  Its block device, or each member of a
 * btrfs, walked through its mappings' slaves and its loop devices'
 * backing files.  One with no block device (NFS's, SMB's) has none.  0,
 * or -1 (a chain too deep, more than max, or a btrfs not read).
 */
#define SYS_DEV_DISKS		8
int	sys_fd_disks(int fd, char out[][PATH_MAX], size_t max, size_t *n);

/* DRM's character major, and its render nodes' minors (Linux). */
#define SYS_DRM_MAJOR		226
#define SYS_RENDER_MIN		128
#define SYS_RENDER_MAX		192

/*
 * The minor of the render node of the PCI device addr (dddd:bb:dd.f)
 * under sysroot, from its drm directory; -1 for none.
 */
int	sys_render_minor(const char *sysroot, const char *addr);

/*
 * Whether the box under sysroot (a sysfs root, /sys) has an IOMMU on: a
 * group in kernel/iommu_groups.  No IOMMU, no dom0: no device is kept
 * from dom0's memory.
 */
int	sys_iommu(const char *sysroot);

/*
 * A USB device's port name, "B-P" or "B-P.P...": digits, one '-', dots;
 * never a root hub's ("usbN") or an interface's (':').  Its bytes with
 * the NUL: SYS_USB_PORT at most.
 */
#define SYS_USB_PORT	32
int	sys_usb_port_ok(const char *s);

/*
 * The USB devices under the PCI function addr (dddd:bb:dd.f) in sysroot,
 * by their port names, in bus/usb/devices order: the first max into
 * port, all counted into *n.  0, or -1 when the function or the list is
 * unread, the list cut short, or a device's path unresolved: one may be
 * under it, uncounted.
 */
int	sys_usb_under(const char *sysroot, const char *addr,
	    char port[][SYS_USB_PORT], size_t max, size_t *n);

/*
 * The USB device at port under sysroot as a record: its port, its
 * attributes (idVendor, idProduct, bcdDevice, the class triple), its
 * strings (serial, manufacturer, product; "" each one absent), its
 * classes (sys_usb_classes; zeros none read) and whether it is
 * authorized.  0, or -1 (a bad port, an attribute that does not read);
 * the caller judges what it says.
 */
struct bus_dev_usb;
int	sys_usb_dev(const char *sysroot, const char *port,
	    struct bus_dev_usb *u);

/*
 * A record's id, vendor << 16 | product, as F7 draws it and an ACCEPT
 * and an AUTH carry it: its attributes' hex (bus_msg_validate_dev_usb
 * holds them to four digits each).
 */
uint32_t	sys_usb_id(const struct bus_dev_usb *u);

/*
 * A USB device's classes, a bit a class: its own (none for 00 and ef,
 * which say "see each interface") and each interface's,
 * of every configuration, from the descriptors the kernel read at its
 * coming, so a device not authorized has them too, read to their end.
 * 0, or -1 (none read, no device descriptor first, or a read that
 * failed), set all zeros then.
 */
#define SYS_USB_CDC		0x02
#define SYS_USB_HID		0x03
#define SYS_USB_DISK		0x08
#define SYS_USB_HUB		0x09
#define SYS_USB_CDC_DATA	0x0a
#define SYS_USB_VENDOR		0xff
#define SYS_USB_SET		32
#define SYS_USB_HAS(s, c)	(((s)[(c) >> 3] >> ((c) & 7)) & 1)
#define SYS_USB_ADD(s, c)	((s)[(c) >> 3] |= (uint8_t)(1U << ((c) & 7)))
int	sys_usb_classes(const char *sysroot, const char *port,
	    uint8_t set[SYS_USB_SET]);

/*
 * The interfaces of cls's classes of the USB device at port held again:
 * authorized 0, their drivers unbound.  0, or -1 (one not written).
 */
int	sys_usb_ifaces_hold(const char *sysroot, const char *port,
	    const uint8_t cls[SYS_USB_SET]);

/* The interfaces of the USB device at port that are held: n, or -1. */
int	sys_usb_ifaces_held(const char *sysroot, const char *port);

/*
 * Whether the USB device at port is let in in part: authorized, an
 * interface of it held (one class let in, another not).  1 or 0.
 */
int	sys_usb_part(const char *sysroot, const char *port);

/*
 * Whether the strings of the USB device at port read without its lock
 * waiting: not authorized (no probe runs) or its driver bound (its probe
 * done).  A BadUSB stretches a probe for seconds a transfer, with the
 * lock held.  1 or 0; 0 for a bad port.
 */
int	sys_usb_strings_safe(const char *sysroot, const char *port);

/*
 * Each root hub's interfaces held at their coming
 * (interface_authorized_default 0), so a device authorized binds no
 * driver until sys_usb_ifaces_let lets its interfaces in: 0, or -1 when
 * a write failed.
 */
int	sys_usb_hold(const char *sysroot);

/*
 * The interfaces of the authorized USB device at port whose class want
 * holds, let in: those of any class but HID's first, each authorized,
 * then each probed (a CDC driver claims the data interface beside its
 * own, so none is probed before all are authorized), then each looked at
 * for a network link.  With net not NULL (dev.vm's, whose adapter may
 * be the uplink) a network adapter (*net 1) keeps its HID interfaces
 * out: one that also types.  Any other device, and every one with net
 * NULL (the dom0's: its record names the classes), has its HID
 * interfaces let in the same way.  One whose class does not read stays
 * out.  0, or -1 when a write failed.
 */
int	sys_usb_ifaces_let(const char *sysroot, const char *port,
	    const uint8_t want[SYS_USB_SET], int *net);

/*
 * Into the directory dir, the part of sysroot that libdrm's device scan
 * reads for render node minor (xf86drm.c, its Linux paths): the link
 * dev/char/226:minor, the node's directory under devices/ with its
 * uevent and its device link, and its PCI device's directory with copies
 * of uevent, vendor, device, subsystem_vendor, subsystem_device and
 * revision and its subsystem link; for a platform device's node, its
 * uevent and subsystem link instead (the gfx VM's slot devices).  Each
 * link's text as sysroot has it; nothing else of the device, so no
 * metrics directory, no other node and no card*.  Directories 0755,
 * files 0444.  0, or -1 with why in errbuf.
 */
int	sys_gfx_subset(const char *sysroot, int minor, int dir, char *errbuf,
	    size_t errlen);

#endif /* _SYSFS_H_ */
