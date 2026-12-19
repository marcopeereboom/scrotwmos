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
 * wl_f7.h -- F7's words (wl_panel.c samples and draws): the list's rows,
 * its keys (wl_fscreen.h), the remove and accept popups, and the USB
 * device detail: Enter on a USB row opens it, Esc goes back.  The detail's
 * lines, a label each, are read from a sysfs root once on open.  No
 * compositor in any of it (regress/test_f7_detail.c, test_fscreen.c).
 * wl_panel.c asks the monitor whether a device is kept and draws.
 */

#ifndef SWM_WL_F7_H
#define SWM_WL_F7_H

#include "bin/swm-wl/wl_answer.h"	/* struct ans_pass */
#include "bin/swm-wl/wl_fscreen.h"
#include "lib/libbus/bus_msg.h"		/* struct bus_dev_usb */
#include "lib/libsession/sysfs.h"	/* SYS_USB_SET */

#include <limits.h>			/* NAME_MAX */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define F7_DLINES	32
#define F7_DCOLS	160
#define F7_DLABEL	PANEL_STATUS_W	/* a label's bytes */
#define F7_DIFS		8	/* interfaces a line each; more counted */
#define F7_DSTR		48	/* a string descriptor's bytes shown */

/* Whether the monitor keeps a device (HELPER_DEVICE_KEPT). */
#define F7_KEPT_UNREAD	(-1)	/* not asked: strings wait on a probe */
#define F7_KEPT_NONE	0
#define F7_KEPT		1

/* An input node the compositor was handed (its record, main.c). */
struct f7_take {
	const char	*sysname;	/* "event5" */
	bool		 refused, gone;
};

struct f7_detail {
	char	port[NAME_MAX + 1];	/* the device open; "" the list */
	char	l[F7_DLINES][F7_DCOLS];
	int	n;
};

/* A USB device's or interface's class (usb.org's base class codes). */
const char	*f7_class(unsigned int);
/*
 * Whether the dom0's USB device at port under sysroot is let in and
 * nothing drives it: the USB core's driver on it, its probe done, and
 * none on an interface.  A NIC on a controller that stays in dom0 is
 * one: dom0 has no network driver.
 */
bool	f7_unused(const char *, const char *);
/* d opened on port (B-P, a hub's B-P.P...): 0, or -1 for no port. */
int	f7_detail_open(struct f7_detail *, const char *);
/*
 * d's lines from sysroot: port, id, firmware, maker, product, serial
 * (each "-" if none; not read unless sys_usb_strings_safe), speed and USB
 * version, class, each interface (class, driver, nodes), power, who uses
 * it (take, ntake: the compositor's inputs), state (removed: F7 put it
 * out), whether it is kept (F7_KEPT*), time plugged in.
 */
void	f7_detail_fill(struct f7_detail *, const char *,
	    const struct f7_take *, int, bool, int);
/*
 * d's lines of dev.vm's device u, as its bus said it: the lines its
 * record has (port, id, firmware, maker, product, serial, class), where it
 * is, its state and whether it is kept; none of sysfs's, dev.vm's.  u
 * NULL: gone.
 */
void	f7_detail_fill_vm(struct f7_detail *, const struct bus_dev_usb *, bool,
	    int);
/* Line idx of d into raw: from 1 a line each; 0, the keys line's, "". */
void	f7_detail_line(const struct f7_detail *, int, char *, size_t);

/*
 * The list's rows, each table's header and row; no '>' but on a USB
 * row, which Enter opens.  Its status lines are panel_status's.
 */
void	f7_in_head(char *, size_t);
/* An input: its state, kind, USB port or "-", and name. */
void	f7_in_row(char *, size_t, const char *, const char *, const char *,
	    const char *);
void	f7_usb_head(char *, size_t);
/* A USB device: its port, vendor, product, state and class words. */
void	f7_usb_row(char *, size_t, const char *, unsigned int, unsigned int,
	    const char *, const char *);
/*
 * A waiting USB device: its port, vendor, product, class words and why
 * it waits, and the key that accepts it; with remove (one recorded) the
 * key that removes it too.
 */
void	f7_wait_head(char *, size_t);
void	f7_wait_row(char *, size_t, const char *, unsigned int, unsigned int,
	    const char *, const char *, bool);
void	f7_out_head(char *, size_t);
/* An output: name, make and model, w x h at Hz, scale, the focus's. */
void	f7_out_row(char *, size_t, const char *, const char *, int, int,
	    int, double, bool);
/*
 * Input node sysname's USB port from sysroot ("1-2", its device's path
 * through sysfs), into buf; "-" when not on USB.
 */
void	f7_input_port(const char *, const char *, char *, size_t);

/*
 * port's classes, as the monitor reads them (sys_usb_classes, no lock),
 * into set, and as words onto buf, by their codes; "unknown" none read,
 * set all zeros.
 */
#define F7_CLASSES	96	/* the words' bytes */
void	f7_classes(const char *, const char *, char *, size_t,
	    uint8_t [SYS_USB_SET]);
/*
 * set's classes as words onto buf, by their codes; with was (a record's
 * set) not NULL each of set's alone "+", each of was's alone "-" too.
 * "unknown" for none.
 */
void	f7_class_words(const uint8_t [SYS_USB_SET],
	    const uint8_t [SYS_USB_SET], char *, size_t);

/*
 * The monitor's records of the waiting devices, the dom0's and dev.vm's,
 * as F7 asked them (DEVICE RECORD), one ask out at a time.  A device is
 * whose it is (vm), its port, its devnum (each plug's own; dev.vm's, whose
 * DEV_USB has none, its record's identity folded: usb_rec_ident) and the
 * classes drawn: a replug, another device, or other
 * classes, is a device not yet asked.  An answer that did not come (the
 * monitor busy or gone), or a device not read (its probe holding it), is
 * dropped, so the device is asked again.
 * Dropped whole on an act's answer, which can change a record, on F7's
 * open, and when full.
 */
#define F7_RECS		32
struct f7_rec {
	bool		vm;			/* dev.vm's: its ports */
	char		port[SYS_USB_PORT];
	unsigned int	devnum;
	uint8_t		set[SYS_USB_SET];	/* drawn when asked */
	uint8_t		was[SYS_USB_SET];	/* its record's, has */
	bool		answered, has;
};
struct f7_recs {
	struct f7_rec	r[F7_RECS];
	int		n, asked;
};
enum f7_rec_is { F7_REC_UNKNOWN, F7_REC_SAME, F7_REC_CHANGED };
/*
 * The device's record as answered: F7_REC_CHANGED, was its record's
 * classes, not set; F7_REC_SAME, none or set's; F7_REC_UNKNOWN, not
 * asked or not answered.
 */
enum f7_rec_is	f7_rec_look(const struct f7_recs *, bool, const char *,
		    unsigned int, const uint8_t [SYS_USB_SET],
		    uint8_t [SYS_USB_SET]);
/* The device asked: its entry, the one f7_rec_answer fills. */
void	f7_rec_ask(struct f7_recs *, bool, const char *, unsigned int,
	    const uint8_t [SYS_USB_SET]);
/*
 * The ask's answer, privsep_async_device_record's rc and its classes:
 * 0 a record, 1 none; any other none come or not read (the entry
 * dropped, so asked again).  Whether an entry took it.
 */
bool	f7_rec_answer(struct f7_recs *, int, const uint8_t [SYS_USB_SET]);
void	f7_rec_drop(struct f7_recs *);

/*
 * F7's own keys (wl_fscreen.h), on the list and on a device opened.  The
 * list's state: the row selected waits (a), or can be removed (d): one
 * accepted, or one waiting whose classes are not its record's.
 */
extern const struct panel_keys	f7_keys_list, f7_keys_open;
#define F7_S_BLOCKED	PANEL_S_OWN(2)
#define F7_S_REMOVES	PANEL_S_OWN(3)

/*
 * d's or a's popup on a USB device: the port and id it was asked of, the
 * monitor refusing another id there; its words in its own buffers.
 */
struct f7_ask {
	char			port[NAME_MAX + 1];
	uint32_t		id;		/* vendor << 16 | product */
	uint8_t			cls[SYS_USB_SET];	/* a dom0 USB one's */
	bool			accept;
	char			ask[64];
	char			what[128];	/* id and classes: the facts */
	char			says[2 * F7_DSTR + 16];	/* its own words */
	char			cost[F7_DCOLS];
	struct ans_pass		pw;		/* an accept's password */
	char			field[ANS_PASS_LINE];
	struct panel_popup	p;
};

/*
 * A key on a's popup: an accept's or a remove's password typed into its
 * field (Enter with one typed ACTs, with none ENDs; Backspace and a
 * character DRAW the field again).  Esc ENDs.  F7_ASK_ACT keeps the
 * password for the act; f7_ask_end wipes it, after the act's request
 * has it.
 */
enum f7_ask_do { F7_ASK_NONE, F7_ASK_DRAW, F7_ASK_END, F7_ASK_ACT };
enum f7_ask_do	f7_ask_key(struct f7_ask *, enum panel_answer, const char *,
		    size_t);
void		f7_ask_end(struct f7_ask *);

/*
 * a's words for removing (accept false) or accepting port, as sysroot has
 * it, the id id drawn: what it is, what it says, what it stops in use,
 * and a CAUTION, a disk's or a keyboard's; the classes drawn into cls,
 * an ACCEPT's.  Its answer the caller's.
 * 0, or -1 for no such port.
 */
int	f7_ask_fill(struct f7_ask *, const char *, const char *, uint32_t,
	    const struct f7_take *, int, bool);
/*
 * a's words for dev.vm's device u, the id id drawn, from its record:
 * class by interface is none read before it binds, so it can be a
 * keyboard, and its CAUTION says so.
 */
void	f7_ask_fill_vm(struct f7_ask *, const struct bus_dev_usb *, uint32_t,
	    bool);
/*
 * a's words for the Thunderbolt device name, the id id drawn (vendor <<
 * 16 | device), its vendor's and its own names as its firmware says them:
 * an accept builds its PCIe link.  An accept's CAUTION, F7_CAUTION_TB.
 */
/*
 * A Thunderbolt accept's CAUTION: an eGPU's own outputs show its VM
 * with no mark.  Its PCIe functions show only once it is accepted, so a
 * card with outputs is not known before: said for any.
 */
#define F7_CAUTION_TB							\
	"screens on a graphics card in it show the card's VM, with no "	\
	"mark; dom0 never asks a password there"
void	f7_ask_fill_tb(struct f7_ask *, const char *, uint32_t, const char *,
	    const char *, bool);
/*
 * a's words for a unit behind a Thunderbolt device: its PCI address
 * addr, the id id drawn, its role (monitor_keys.h enum tb_role) and its
 * device's name link; where an accept sends it (a GPU to the egpu VM, a
 * NIC to the net VM, an xHCI to dev.vm), what a remove stops.  No
 * CAUTION: its device's
 * accept said it.
 */
void	f7_ask_fill_unit(struct f7_ask *, const char *addr, uint32_t id,
	    int role, const char *link, bool accept);

#endif /* SWM_WL_F7_H */
