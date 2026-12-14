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
/* d opened on port (B-P, a hub's B-P.P...): 0, or -1 for no port. */
int	f7_detail_open(struct f7_detail *, const char *);
/*
 * Whether port's strings read without its lock waiting: unauthorized
 * (no probe runs) or its driver bound (its probe done).  A BadUSB
 * stretches a probe for seconds a transfer, with the lock held.
 */
bool	f7_detail_safe(const char *, const char *);
/*
 * d's lines from sysroot: port, id, firmware, maker, product, serial
 * (each "-" if none; not read unless f7_detail_safe), speed and USB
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
 * it waits, and the key that accepts it.
 */
void	f7_wait_head(char *, size_t);
void	f7_wait_row(char *, size_t, const char *, unsigned int, unsigned int,
	    const char *, const char *);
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
 * port's classes as words onto buf, from sysroot: its own, else, class 00
 * or ef, each interface descriptor's, every configuration's, each once,
 * as the kernel cached them at enumeration (no lock); "unknown" none.
 * Each one a bit of seen, by its code (F7_HAS).
 */
#define F7_CLASSES	96	/* the words' bytes */
#define F7_SEEN		32	/* 256 classes, a bit each */
#define F7_HAS(seen, c)	(((seen)[(c) / 8] >> ((c) % 8)) & 1)
#define F7_SET(seen, c)	((seen)[(c) / 8] |= (unsigned char)(1 << (c) % 8))
void	f7_classes(const char *, const char *, char *, size_t,
	    unsigned char [F7_SEEN]);

/*
 * F7's own keys (wl_fscreen.h), on the list and on a device opened.  The
 * list's state: the row selected waits, or is accepted.
 */
extern const struct panel_keys	f7_keys_list, f7_keys_open;
#define F7_S_BLOCKED	PANEL_S_OWN(2)
#define F7_S_ACCEPTED	PANEL_S_OWN(3)

/*
 * d's or a's popup on a USB device: the port and id it was asked of, the
 * monitor refusing another id there; its words in its own buffers.
 */
struct f7_ask {
	char			port[NAME_MAX + 1];
	uint32_t		id;		/* vendor << 16 | product */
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
 * A key on a's popup: an accept's password typed into its field (Enter
 * with one typed ACTs, with none ENDs; Backspace and a character DRAW
 * the field again); a remove's y ACTs.  Esc, or any other key on a
 * remove, ENDs.  F7_ASK_ACT keeps the password for the act; f7_ask_end
 * wipes it, after the act's request has it.
 */
enum f7_ask_do { F7_ASK_NONE, F7_ASK_DRAW, F7_ASK_END, F7_ASK_ACT };
enum f7_ask_do	f7_ask_key(struct f7_ask *, enum panel_answer, const char *,
		    size_t);
void		f7_ask_end(struct f7_ask *);

/*
 * a's words for removing (accept false) or accepting port, as sysroot has
 * it, the id id drawn: what it is, what it says, what it stops in use,
 * and a CAUTION, a disk's or a keyboard's.  Its answer the caller's.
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

#endif /* SWM_WL_F7_H */
