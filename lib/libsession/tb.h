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

#ifndef _SESSION_TB_H_
#define _SESSION_TB_H_

/*
 * tb -- the Thunderbolt devices and domains as the kernel's thunderbolt
 * driver shows them under sysroot (/sys/bus/thunderbolt/devices), read
 * and let in.  The firmware's security level "user" holds a device's
 * PCIe tunnel until authorized is written; the PCI hold
 * (device_pci_hold) keeps the functions that come then from any dom0
 * driver.
 */

#include <stddef.h>
#include <stdint.h>

#include "lib/libsession/usb_floor.h"	/* struct usb_ident */

/*
 * A device's name: its domain, a dash, its route in hex ("0-1",
 * "0-301").  A domain ("domain0"), a host link ("0-1.1") and the host's
 * own router (route 0, "0-0") are none.
 */
#define TB_NAME		32
int	tb_name_ok(const char *name);
/*
 * The device name hangs from, by its route (each byte a port, the last
 * hop the top one): its name into parent ("0-1" for "0-301"), 0; 1 when
 * it hangs from the host's router; -1 for no device's name.
 */
int	tb_parent(const char *name, char *parent, size_t len);

/*
 * The index of record r's entry that names a unit of role (monitor_keys.h
 * enum tb_role, gpu_tb_role's), vendor and device, its ids exact; or -1:
 * none, and storage and other never.
 */
struct tb_rec;
int	tb_unit_find(const struct tb_rec *r, int role, uint16_t vendor,
	    uint16_t device);

/*
 * A device as read: its ids, its names and its unique_id, each NUL'd, ""
 * or 0 absent; known when its ids and unique_id all read, its identity
 * then whole; whether it is authorized; and its directory, held open
 * from the read to tb_close.  What tb_let writes reaches the device
 * read, or none: never another come at its name since.
 */
#define TB_STR		64
struct tb_dev {
	char		name[TB_NAME];
	uint16_t	vendor;
	uint16_t	device;
	char		vendor_name[TB_STR];
	char		device_name[TB_STR];
	char		unique_id[TB_STR];
	int		known;
	int		authorized;
	int		dir;
};

/*
 * name's device under sysroot read into *d, its directory open: 0, or
 * -1 (not one, or its authorized unread), nothing open.
 */
int	tb_open(const char *sysroot, const char *name, struct tb_dev *d);
void	tb_close(struct tb_dev *d);
/* Each device under sysroot opened, given to fn, then closed. */
void	tb_each(const char *sysroot, void (*fn)(struct tb_dev *, void *),
	    void *arg);

/*
 * d's identity, a record's (tag "tb"): its unique_id, ids and names, no
 * place; its ids beside it.  Level "user" lets a device copy another's
 * unique_id, as a USB device can copy ids.
 */
void	tb_ident(const struct tb_dev *d, struct usb_ident *r);

/*
 * d authorized, its tunnel built (on), or its link down where the domain
 * can (off).  0, or -1 (said).
 */
int	tb_let(struct tb_dev *d, int on);

/*
 * Whether each domain is held by the firmware: security "user" or
 * "secure", IOMMU DMA protection on, and no device on its boot list
 * (boot_acl), which the firmware connects before the dom0 runs.  0; 1
 * when one is not, each said; -1 with no domain.
 */
int	tb_domains_safe(const char *sysroot);

#endif /* _SESSION_TB_H_ */
