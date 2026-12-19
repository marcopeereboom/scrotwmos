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
 * wl_f7.c -- F7's USB device detail (wl_panel.c): Enter on a USB row, a label
 * a line, from sysfs.  Every file read here but the three strings is one the
 * kernel answers without the device's lock; the bus power is the raw
 * descriptors', not bMaxPower's (which locks).  The strings (manufacturer,
 * product, serial) lock it: read only while no probe can hold it
 * (sys_usb_strings_safe).  Nothing is followed but the device's own
 * directories: a node is a real directory under an interface, never a
 * link.
 */

#include "bin/swm-wl/wl_f7.h"
#include "lib/libsession/gpu.h"		/* gpu_tb_role_word */
#include "lib/libsession/monitor_keys.h"	/* enum tb_role */
#include "lib/libsession/sysfs.h"	/* sys_usb_port_ok */

#include <sys/stat.h>

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define F7_DESC		4096	/* descriptors read, at most */
#define F7_DEPTH	6	/* an interface's nodes, this deep at most */
#define F7_HOLD		96	/* who has it: its nodes, cut */
#define F7_CUTLEN	(sizeof(PANEL_CUT) - 1)

const char *
f7_class(unsigned int cls)
{
	switch (cls) {
	case 0x01:
		return ("audio");
	case 0x02:
		return ("communications");
	case 0x03:
		return ("human interface");
	case 0x05:
		return ("physical");
	case 0x06:
		return ("image");
	case 0x07:
		return ("printer");
	case 0x08:
		return ("mass storage");
	case 0x09:
		return ("hub");
	case 0x0a:
		return ("cdc data");
	case 0x0b:
		return ("smart card");
	case 0x0d:
		return ("content security");
	case 0x0e:
		return ("video");
	case 0x0f:
		return ("healthcare");
	case 0x10:
		return ("audio/video");
	case 0x11:
		return ("billboard");
	case 0x12:
		return ("usb-c bridge");
	case 0x13:
		return ("bulk display");
	case 0x3c:
		return ("i3c");
	case 0xdc:
		return ("diagnostic");
	case 0xe0:
		return ("wireless");
	case 0xef:
		return ("miscellaneous");
	case 0xfe:
		return ("application");
	case 0xff:
		return ("vendor's own");
	default:
		return ("unknown");
	}
}

int
f7_detail_open(struct f7_detail *d, const char *port)
{
	memset(d, 0, sizeof(*d));
	if (!sys_usb_port_ok(port))
		return (-1);
	(void)strlcpy(d->port, port, sizeof(d->port));
	return (0);
}

/* dir/driver's last part into buf; "" if none bound. */
static void
f7_driver(const char *dir, char *buf, size_t len)
{
	char	path[PATH_MAX], to[PATH_MAX];
	char	*p;
	ssize_t	n;

	buf[0] = '\0';
	if (snprintf(path, sizeof(path), "%s/driver", dir) >=
	    (int)sizeof(path) || (n = readlink(path, to, sizeof(to) - 1)) <= 0)
		return;
	to[n] = '\0';
	p = strrchr(to, '/');
	(void)strlcpy(buf, p != NULL ? p + 1 : to, len);
}

/*
 * Whether dev's driver, or its interface's, uses it: one bound, not the
 * USB core's own "usb", which every device let in has.
 */
static bool
f7_uses(const char *drv)
{
	return (drv[0] != '\0' && strcmp(drv, "usb") != 0);
}

bool
f7_unused(const char *sysroot, const char *port)
{
	struct dirent	*de;
	DIR		*dd;
	char		 dev[PATH_MAX], path[PATH_MAX], v[4], drv[64];
	size_t		 plen = strlen(port);
	bool		 used = false;

	if (!sys_usb_port_ok(port) || snprintf(dev, sizeof(dev),
	    "%s/bus/usb/devices/%s", sysroot, port) >= (int)sizeof(dev) ||
	    sys_line(dev, "authorized", v, sizeof(v)) != 0 ||
	    strcmp(v, "1") != 0)
		return (false);
	/* "usb" bound only once its interfaces' probes are done. */
	f7_driver(dev, drv, sizeof(drv));
	if (strcmp(drv, "usb") != 0 || (dd = opendir(dev)) == NULL)
		return (false);
	while (!used && (de = readdir(dd)) != NULL) {
		if (strncmp(de->d_name, port, plen) != 0 ||
		    de->d_name[plen] != ':' || snprintf(path, sizeof(path),
		    "%s/%s", dev, de->d_name) >= (int)sizeof(path))
			continue;
		f7_driver(path, drv, sizeof(drv));
		used = drv[0] != '\0';
	}
	(void)closedir(dd);
	return (!used);
}

static void	f7_dadd(struct f7_detail *, const char *, const char *, ...)
		    __attribute__((__format__(__printf__, 3, 4)));

/* buf, of len bytes, full: its last bytes PANEL_CUT. */
static void
f7_cut(char *buf, size_t len)
{
	if (len > F7_CUTLEN)
		(void)memcpy(buf + len - 1 - F7_CUTLEN, PANEL_CUT,
		    F7_CUTLEN + 1);
}

/* Whether buf ends in PANEL_CUT. */
static bool
f7_cut_at(const char *buf)
{
	size_t	n = strlen(buf);

	return (n >= F7_CUTLEN && strcmp(buf + n - F7_CUTLEN, PANEL_CUT) == 0);
}

/* d's next line: its label, then its text printf-style, PANEL_CUT where cut. */
static void
f7_dadd(struct f7_detail *d, const char *label, const char *fmt, ...)
{
	va_list	ap;
	char	v[F7_DCOLS];
	int	m;

	if (d->n >= F7_DLINES)
		return;
	va_start(ap, fmt);
	m = vsnprintf(v, sizeof(v), fmt, ap);
	va_end(ap);
	if (m < 0)
		return;
	if (panel_status(d->l[d->n], F7_DCOLS, label, v) >= F7_DCOLS)
		f7_cut(d->l[d->n], F7_DCOLS);
	d->n++;
}

/* s onto buf, ", " between; PANEL_CUT once it is full. */
static void
f7_cat(char *buf, size_t len, const char *s)
{
	size_t	n = strlen(buf);

	if (f7_cut_at(buf))
		return;
	if (snprintf(buf + n, len - n, "%s%s", n > 0 ? ", " : "", s) >=
	    (int)(len - n))
		f7_cut(buf, len);
}

/* Whether name is pre and digits after it ("event5" of "event"). */
static bool
f7_numbered(const char *name, const char *pre)
{
	size_t	n = strlen(pre);

	return (strncmp(name, pre, n) == 0 && name[n] != '\0' &&
	    strspn(name + n, "0123456789") == strlen(name + n));
}

/*
 * The nodes under dir, depth more at most, onto buf: each input event
 * node, "compositor" before it when the compositor was handed it, or
 * "refused" after; each block device (not its partitions), network
 * interface, sound card, tty and video node.  Real directories only.
 */
static void
f7_nodes(const char *dir, int depth, const struct f7_take *take, int ntake,
    char *buf, size_t len)
{
	static const char *const	 cls[] = { "block", "net", "sound",
		"tty", "video4linux" };
	struct dirent			*de;
	struct stat			 st;
	DIR				*d;
	char				 path[PATH_MAX], one[NAME_MAX + 32];
	const char			*base;
	size_t				 k;
	int				 i;
	bool				 isdir, leaf = false;

	if (depth < 0 || (d = opendir(dir)) == NULL)
		return;
	base = strrchr(dir, '/') != NULL ? strrchr(dir, '/') + 1 : dir;
	for (k = 0; k < sizeof(cls) / sizeof(cls[0]); k++)
		if (strcmp(base, cls[k]) == 0)
			leaf = true;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.' || snprintf(path, sizeof(path),
		    "%s/%s", dir, de->d_name) >= (int)sizeof(path))
			continue;
		isdir = de->d_type == DT_DIR;
		if (de->d_type == DT_UNKNOWN)
			isdir = lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
		if (!isdir)
			continue;
		if (leaf) {
			f7_cat(buf, len, de->d_name);
			continue;
		}
		if (f7_numbered(de->d_name, "event")) {
			for (i = 0; i < ntake && (take[i].gone ||
			    strcmp(take[i].sysname, de->d_name) != 0); i++)
				;
			(void)snprintf(one, sizeof(one), "%s%s%s",
			    i < ntake && !take[i].refused ? "compositor " : "",
			    de->d_name, i < ntake && take[i].refused ?
			    " refused" : "");
			f7_cat(buf, len, one);
			continue;
		}
		f7_nodes(path, depth - 1, take, ntake, buf, len);
	}
	(void)closedir(d);
}

static int
f7_strcmp(const void *a, const void *b)
{
	return (strcmp(*(char *const *)a, *(char *const *)b));
}

/*
 * The interfaces of the active configuration, B-P:C.I, by name: a line
 * each, its class, its driver and its nodes; past F7_DIFS counted.
 * Their nodes and drivers onto hold.  The number found.
 */
static int
f7_ifaces(struct f7_detail *d, const char *dev, const struct f7_take *take,
    int ntake, char *hold, size_t hlen)
{
	struct dirent	*de;
	DIR		*dd;
	char		*name[F7_DLINES], path[PATH_MAX], v[16], drv[64];
	char		 nodes[F7_HOLD], label[NAME_MAX + 4];
	size_t		 plen = strlen(d->port);
	int		 i, n = 0, more = 0;

	if ((dd = opendir(dev)) == NULL)
		return (0);
	while ((de = readdir(dd)) != NULL)
		if (strncmp(de->d_name, d->port, plen) == 0 &&
		    de->d_name[plen] == ':') {
			if (n == F7_DLINES)
				more++;
			else if ((name[n] = strdup(de->d_name)) != NULL)
				n++;
		}
	(void)closedir(dd);
	qsort(name, (size_t)n, sizeof(name[0]), f7_strcmp);
	for (i = 0; i < n; i++) {
		if (snprintf(path, sizeof(path), "%s/%s", dev, name[i]) >=
		    (int)sizeof(path))
			path[0] = '\0';
		(void)sys_line(path,"bInterfaceClass", v, sizeof(v));
		f7_driver(path, drv, sizeof(drv));
		nodes[0] = '\0';
		f7_nodes(path, F7_DEPTH, take, ntake, nodes, sizeof(nodes));
		if (drv[0] != '\0' && nodes[0] == '\0' &&
		    strstr(hold, drv) == NULL)
			f7_cat(hold, hlen, drv);
		else if (nodes[0] != '\0')
			f7_cat(hold, hlen, nodes);
		if (i >= F7_DIFS) {
			more++;
			free(name[i]);
			continue;
		}
		(void)snprintf(label, sizeof(label), "interface %.4s",
		    name[i] + plen + 1);
		f7_dadd(d, label, "%s  %s%s%s", v[0] != '\0' ?
		    f7_class((unsigned int)strtoul(v, NULL, 16)) : "unknown",
		    drv[0] != '\0' ? drv : "no driver", nodes[0] != '\0' ?
		    "  " : "", nodes);
		free(name[i]);
	}
	if (more > 0)
		f7_dadd(d, "", "and %d more", more);
	return (n);
}

/*
 * The descriptors as the kernel cached them (no lock): its first
 * configuration's bMaxPower and attributes into *ma (milliamps; -1 none)
 * and *self; with no interfaces in sysfs (none configured: waiting), a
 * line each of that configuration's, alternate setting 0, "not bound".
 */
static void
f7_desc(struct f7_detail *d, const char *dev, bool superspeed, bool lines,
    int *ma, bool *self)
{
	unsigned char	db[F7_DESC];
	char		path[PATH_MAX], label[F7_DLABEL + 1];
	size_t		dn, o;
	FILE		*f;
	int		cfg = 0, nif = 0;

	*ma = -1;
	*self = false;
	if (snprintf(path, sizeof(path), "%s/descriptors", dev) >=
	    (int)sizeof(path) || (f = fopen(path, "re")) == NULL)
		return;
	dn = fread(db, 1, sizeof(db), f);
	(void)fclose(f);
	for (o = 18; o + 2 <= dn && db[o] >= 2; o += db[o]) {
		if (db[o + 1] == 0x02 && db[o] >= 9 && o + 9 <= dn) {
			if (cfg++ > 0)
				break;
			*self = (db[o + 7] & 0x40) != 0;
			*ma = db[o + 8] * (superspeed ? 8 : 2);
		} else if (lines && db[o + 1] == 0x04 && db[o] >= 9 &&
		    o + 9 <= dn && db[o + 3] == 0) {
			if (nif++ >= F7_DIFS)
				continue;
			(void)snprintf(label, sizeof(label), "interface %u",
			    db[o + 2]);
			f7_dadd(d, label, "%s  no driver",
			    f7_class(db[o + 5]));
		}
	}
	if (nif > F7_DIFS)
		f7_dadd(d, "", "and %d more", nif - F7_DIFS);
}

/*
 * The lines a device's record has, the dom0's read from sysfs or dev.vm's
 * as its bus said it: its port, where (" in dev.vm", or ""), its id,
 * firmware and class from at (idVendor, idProduct, bcdDevice,
 * bDeviceClass, in hex), and its maker, product and serial, s in that
 * order ("" none; s NULL: not read, its driver starts).
 */
static void
f7_detail_id(struct f7_detail *d, const char *where, const char *const *at,
    const char *const *s)
{
	static const char *const	 label[] = { "maker", "product",
		"serial" };
	char				 one[F7_DSTR + 8];
	unsigned long			 bcd, cls;
	size_t				 k;

	f7_dadd(d, "port", "%s%s", d->port, where);
	f7_dadd(d, "id", "%04lx:%04lx", strtoul(at[0], NULL, 16) & 0xffff,
	    strtoul(at[1], NULL, 16) & 0xffff);
	bcd = strtoul(at[2], NULL, 16);
	f7_dadd(d, "firmware", "%lx.%02lx", bcd >> 8 & 0xff, bcd & 0xff);
	for (k = 0; k < sizeof(label) / sizeof(label[0]); k++) {
		if (s == NULL) {
			f7_dadd(d, label[k], "not read: driver starts");
			continue;
		}
		(void)strlcpy(one, s[k], sizeof(one));
		if (strlen(one) > F7_DSTR)
			f7_cut(one, F7_DSTR + 1);
		f7_dadd(d, label[k], "%s", one[0] != '\0' ? one : "-");
	}
	cls = strtoul(at[3], NULL, 16);
	f7_dadd(d, "class", "%s", cls == 0x00 ? "by interface" :
	    f7_class((unsigned int)cls));
}

/*
 * The state lines: waiting, removed, unused (accepted, nothing drives it)
 * or accepted, and whether it is kept.
 */
static void
f7_detail_state(struct f7_detail *d, bool waiting, bool removed,
    bool unused, int kept)
{
	f7_dadd(d, "state", "%s", removed && waiting ? "removed" : waiting ?
	    "waiting" : unused ? "unused" : "accepted");
	f7_dadd(d, "remembered", "%s", kept == F7_KEPT ? "yes" :
	    kept == F7_KEPT_NONE ? "no" : "not read: driver starts");
}

_Static_assert(BUS_DEV_VENDOR == 0 && BUS_DEV_PRODUCT == 1 &&
    BUS_DEV_CLASS == 3, "a record's attributes: vendor, product, bcd, class");

void
f7_detail_fill_vm(struct f7_detail *d, const struct bus_dev_usb *u,
    bool removed, int kept)
{
	const char	*at[4], *s[3];
	char		 cls[F7_CLASSES];
	size_t		 k;

	d->n = 0;
	if (u == NULL) {
		f7_dadd(d, "port", "%s  gone", d->port);
		return;
	}
	for (k = 0; k < 4; k++)
		at[k] = u->attr[k];	/* vendor, product, bcd, class */
	s[0] = u->str[BUS_DEV_MAKER];
	s[1] = u->str[BUS_DEV_NAME];
	s[2] = u->str[0];
	f7_detail_id(d, "  in dev.vm", at, s);
	/* Its interfaces' too, as dev.vm read them: what a record keeps. */
	f7_class_words(u->cls, NULL, cls, sizeof(cls));
	f7_dadd(d, "classes", "%s", cls);
	f7_detail_state(d, !u->authorized, removed, false, kept);
}

void
f7_detail_fill(struct f7_detail *d, const char *sysroot,
    const struct f7_take *take, int ntake, bool removed, int kept)
{
	static const char *const	 str[] = { "manufacturer", "product",
		"serial" };
	char		dev[PATH_MAX], v[16], w[16], s[3][F7_DSTR + 8];
	char		hold[F7_HOLD], drv[16], id[4][16];
	const char	*ver, *sp[3], *ip[4];
	unsigned long	ms;
	size_t		k;
	int		ma;
	bool		safe, waiting, self, ss;

	d->n = 0;
	if (snprintf(dev, sizeof(dev), "%s/bus/usb/devices/%s", sysroot,
	    d->port) >= (int)sizeof(dev) || access(dev, F_OK) != 0) {
		f7_dadd(d, "port", "%s  gone", d->port);
		return;
	}
	(void)sys_line(dev,"authorized", v, sizeof(v));
	waiting = strcmp(v, "0") == 0;
	safe = sys_usb_strings_safe(sysroot, d->port);
	for (k = 0; k < sizeof(str) / sizeof(str[0]); k++) {
		s[k][0] = '\0';
		if (safe)
			(void)sys_line(dev,str[k], s[k], sizeof(s[k]));
		sp[k] = s[k];
	}
	(void)sys_line(dev,"idVendor", id[0], sizeof(id[0]));
	(void)sys_line(dev,"idProduct", id[1], sizeof(id[1]));
	(void)sys_line(dev,"bcdDevice", id[2], sizeof(id[2]));
	(void)sys_line(dev,"bDeviceClass", id[3], sizeof(id[3]));
	for (k = 0; k < 4; k++)
		ip[k] = id[k];
	f7_detail_id(d, "", ip, safe ? sp : NULL);
	(void)sys_line(dev,"speed", v, sizeof(v));
	(void)sys_line(dev,"version", w, sizeof(w));
	ss = strtoul(v, NULL, 10) >= 5000;
	ver = w + strspn(w, " ");
	f7_dadd(d, "speed", "%s%s  USB %s", v[0] != '\0' ? v : "-",
	    v[0] != '\0' ? " Mb/s" : "", ver[0] != '\0' ? ver : "-");
	hold[0] = '\0';
	k = (size_t)f7_ifaces(d, dev, take, ntake, hold, sizeof(hold));
	f7_desc(d, dev, ss, k == 0, &ma, &self);
	if (ma >= 0)
		f7_dadd(d, "power", "%d mA max%s", ma, self ?
		    "  self-powered" : "");
	else
		f7_dadd(d, "power", "-");
	f7_driver(dev, drv, sizeof(drv));
	f7_dadd(d, "used by", "%s%s%s", hold[0] != '\0' || f7_uses(drv) ?
	    "dom0" : "none", hold[0] != '\0' ? ": " : "", hold);
	f7_detail_state(d, waiting, removed, f7_unused(sysroot, d->port),
	    kept);
	(void)sys_line(dev,"power/connected_duration", v, sizeof(v));
	ms = strtoul(v, NULL, 10) / 1000;
	if (v[0] == '\0')
		f7_dadd(d, "plugged in", "-");
	else if (ms >= 3600)
		f7_dadd(d, "plugged in", "%lu h %lu min", ms / 3600,
		    ms % 3600 / 60);
	else if (ms >= 60)
		f7_dadd(d, "plugged in", "%lu min", ms / 60);
	else
		f7_dadd(d, "plugged in", "%lu s", ms);
}

void
f7_detail_line(const struct f7_detail *d, int idx, char *raw, size_t len)
{
	raw[0] = '\0';
	if (idx >= 1 && idx - 1 < d->n)
		(void)strlcpy(raw, d->l[idx - 1], len);
}

/*
 * s into col, cut to width with PANEL_CUT and padded to it, as drawn: a
 * UTF-8 sequence one column.  col has room for width + PANEL_CUT.
 */
static const char *
f7_col(char *col, size_t len, const char *s, int width)
{
	size_t	i;
	int	w = 0;

	(void)strlcpy(col, s, len);
	panel_cut(col, len, width);
	for (i = 0; col[i] != '\0'; i++)
		if (((unsigned char)col[i] & 0xc0) != 0x80)
			w++;
	for (; w < width && i + 1 < len; w++)
		col[i++] = ' ';
	col[i] = '\0';
	return (col);
}

/* The inputs' columns: state, kind, port, name; the last cut, not padded. */
#define F7_IN_FMT	"  %-8s  %-8s  %s  %s"
#define F7_COL		64	/* a column's bytes, its cut mark in */
#define F7_WAIT_A	"  a: accept"	/* a waiting row's keys */
#define F7_WAIT_D	"  d: remove"	/* and a recorded one's */
#define F7_WORD		24	/* a class's word and its mark */

void
f7_in_head(char *raw, size_t len)
{
	char	p[F7_COL];

	(void)snprintf(raw, len, F7_IN_FMT, "input", "kind",
	    f7_col(p, sizeof(p), "port", 8), "name");
}

void
f7_in_row(char *raw, size_t len, const char *state, const char *kind,
    const char *port, const char *name)
{
	char	p[F7_COL], n[F7_COL];

	(void)strlcpy(n, name, sizeof(n));
	panel_cut(n, sizeof(n), 40);
	(void)snprintf(raw, len, F7_IN_FMT, state, kind,
	    f7_col(p, sizeof(p), port, 8), n);
}

/* The USB devices' columns, PANEL_DRILL first on a row. */
#define F7_USB_FMT	"%c %s %-9s  %-8s  %s"

void
f7_usb_head(char *raw, size_t len)
{
	char	p[F7_COL];

	(void)snprintf(raw, len, F7_USB_FMT, ' ', f7_col(p, sizeof(p), "usb",
	    12), "id", "state", "class");
}

void
f7_usb_row(char *raw, size_t len, const char *port, unsigned int vid,
    unsigned int pid, const char *state, const char *cls)
{
	char	id[16], p[F7_COL];

	(void)snprintf(id, sizeof(id), "%04x:%04x", vid & 0xffff,
	    pid & 0xffff);
	(void)snprintf(raw, len, F7_USB_FMT, PANEL_DRILL,
	    f7_col(p, sizeof(p), port, 12), id, state, cls);
}

/* The waiting devices' columns: the USB devices', then why, then a's. */
#define F7_WAIT_FMT	"%c %s %-9s  %-24s  %s"

void
f7_wait_head(char *raw, size_t len)
{
	char	p[F7_COL];

	(void)snprintf(raw, len, F7_WAIT_FMT, ' ', f7_col(p, sizeof(p),
	    "approve", 12), "id", "why it waits", "class");
}

void
f7_wait_row(char *raw, size_t len, const char *port, unsigned int vid,
    unsigned int pid, const char *cls, const char *why, bool remove)
{
	char	id[16], p[F7_COL];
	char	c[F7_CLASSES + sizeof(F7_WAIT_A F7_WAIT_D)];

	(void)snprintf(id, sizeof(id), "%04x:%04x", vid & 0xffff,
	    pid & 0xffff);
	(void)snprintf(c, sizeof(c), "%s%s%s", cls, F7_WAIT_A, remove ?
	    F7_WAIT_D : "");
	(void)snprintf(raw, len, F7_WAIT_FMT, PANEL_DRILL,
	    f7_col(p, sizeof(p), port, 12), id, why, c);
}

void
f7_out_head(char *raw, size_t len)
{
	(void)snprintf(raw, len, "  %-12s %-32s %-16s %5s", "output",
	    "make, model", "mode", "scale");
}

void
f7_out_row(char *raw, size_t len, const char *name, const char *what,
    int w, int h, int hz, double scale, bool focus)
{
	(void)snprintf(raw, len, "  %-12.12s %-32.32s %4dx%-4d %3d Hz %5.2f%s",
	    name, what, w, h, hz, scale, focus ? "  focus" : "");
}

void
f7_input_port(const char *sysroot, const char *sysname, char *buf,
    size_t len)
{
	char		path[PATH_MAX], real[PATH_MAX], seg[NAME_MAX + 1];
	const char	*p, *e, *c;
	size_t		n;

	(void)strlcpy(buf, "-", len);
	if (!f7_numbered(sysname, "event") || snprintf(path, sizeof(path),
	    "%s/class/input/%s/device", sysroot, sysname) >=
	    (int)sizeof(path) || realpath(path, real) == NULL)
		return;
	/* Its first B-P:C.I part: the interface, the device's port first. */
	for (p = real; *p != '\0'; p = *e != '\0' ? e + 1 : e) {
		e = p + strcspn(p, "/");
		c = memchr(p, ':', (size_t)(e - p));
		if (c == NULL || (n = (size_t)(c - p)) >= sizeof(seg))
			continue;
		(void)memcpy(seg, p, n);
		seg[n] = '\0';
		if (sys_usb_port_ok(seg)) {
			(void)strlcpy(buf, seg, len);
			return;
		}
	}
}

static const struct panel_key	f7_list_key[] = {
	{ "a", "accept", "accept selected waiting device: your password, "
	    "remembered after", PANEL_S_ROWS | F7_S_BLOCKED },
	{ "Enter", "open", "open selected USB device: its details",
	    PANEL_S_ROWS },
	{ "d", "remove", "remove selected device: it waits again, "
	    "forgotten, asks first", PANEL_S_ROWS | F7_S_REMOVES },
};

static const char *const	f7_list_note[] = {
	"approve: plugged in, no driver until accepted",
	"unused: accepted, but dom0 has no driver for it and no VM takes it",
	"hotplug on: a new keyboard or pointer is let in, untrusted",
};

/* The list's states: its rows, the row selected; the detail its own. */
const struct panel_keys	f7_keys_list = {
	f7_list_key, sizeof(f7_list_key) / sizeof(f7_list_key[0]),
	f7_list_note, sizeof(f7_list_note) / sizeof(f7_list_note[0]),
	PANEL_S_ROWS | PANEL_S_SCROLLS | F7_S_BLOCKED | F7_S_REMOVES
};
const struct panel_keys	f7_keys_open = { NULL, 0, NULL, 0,
			    PANEL_S_BACK | PANEL_S_SCROLLS };

void
f7_classes(const char *sysroot, const char *port, char *buf, size_t len,
    uint8_t set[SYS_USB_SET])
{
	(void)sys_usb_classes(sysroot, port, set);
	f7_class_words(set, NULL, buf, len);
}

void
f7_class_words(const uint8_t set[SYS_USB_SET],
    const uint8_t was[SYS_USB_SET], char *buf, size_t len)
{
	char		w[F7_WORD];
	unsigned int	c;
	bool		now, then;

	buf[0] = '\0';
	for (c = 0; c < 8 * SYS_USB_SET; c++) {
		now = SYS_USB_HAS(set, c);
		then = was != NULL && SYS_USB_HAS(was, c);
		if (!now && !then)
			continue;
		(void)snprintf(w, sizeof(w), "%s%s", was == NULL ||
		    now == then ? "" : now ? "+" : "-", f7_class(c));
		f7_cat(buf, len, w);
	}
	if (buf[0] == '\0')
		(void)strlcpy(buf, "unknown", len);
}

/* r's entry for the device, or NULL. */
static const struct f7_rec *
f7_rec_find(const struct f7_recs *r, bool vm, const char *port,
    unsigned int devnum, const uint8_t set[SYS_USB_SET])
{
	int	i;

	for (i = 0; i < r->n; i++)
		if (r->r[i].vm == vm && strcmp(r->r[i].port, port) == 0 &&
		    r->r[i].devnum == devnum &&
		    memcmp(r->r[i].set, set, SYS_USB_SET) == 0)
			return (&r->r[i]);
	return (NULL);
}

enum f7_rec_is
f7_rec_look(const struct f7_recs *r, bool vm, const char *port,
    unsigned int devnum, const uint8_t set[SYS_USB_SET],
    uint8_t was[SYS_USB_SET])
{
	const struct f7_rec	*e = f7_rec_find(r, vm, port, devnum, set);

	if (e == NULL || !e->answered)
		return (F7_REC_UNKNOWN);
	if (!e->has || memcmp(e->was, set, SYS_USB_SET) == 0)
		return (F7_REC_SAME);
	memcpy(was, e->was, SYS_USB_SET);
	return (F7_REC_CHANGED);
}

void
f7_rec_ask(struct f7_recs *r, bool vm, const char *port, unsigned int devnum,
    const uint8_t set[SYS_USB_SET])
{
	struct f7_rec	*e;

	if (r->n == F7_RECS)
		r->n = 0;
	e = &r->r[r->n];
	memset(e, 0, sizeof(*e));
	e->vm = vm;
	(void)strlcpy(e->port, port, sizeof(e->port));
	e->devnum = devnum;
	memcpy(e->set, set, SYS_USB_SET);
	r->asked = r->n++;
}

bool
f7_rec_answer(struct f7_recs *r, int rc, const uint8_t cls[SYS_USB_SET])
{
	struct f7_rec	*e;

	/* The asked entry is the last: no ask goes out while one is. */
	if (r->asked >= r->n || r->r[r->asked].answered)
		return (false);		/* dropped since */
	e = &r->r[r->asked];
	if (rc != 0 && rc != 1) {
		r->asked = --r->n;
		return (false);
	}
	e->has = rc == 0;
	if (e->has)
		memcpy(e->was, cls, SYS_USB_SET);
	e->answered = true;
	return (true);
}

void
f7_rec_drop(struct f7_recs *r)
{
	r->n = r->asked = 0;
}

static void	f7_ask_words(struct f7_ask *, bool, const char *, const char *,
		    const uint8_t [SYS_USB_SET], const char *, const char *,
		    const char *);

int
f7_ask_fill(struct f7_ask *a, const char *sysroot, const char *port,
    uint32_t id, const struct f7_take *take, int ntake, bool accept)
{
	struct f7_detail	 tmp;
	char			 dev[PATH_MAX], cls[F7_CLASSES], hold[F7_HOLD];
	char			 maker[F7_DSTR + 8], product[F7_DSTR + 8];

	memset(a, 0, sizeof(*a));
	if (!sys_usb_port_ok(port) || snprintf(dev, sizeof(dev),
	    "%s/bus/usb/devices/%s", sysroot, port) >= (int)sizeof(dev) ||
	    access(dev, F_OK) != 0)
		return (-1);
	(void)strlcpy(a->port, port, sizeof(a->port));
	a->id = id;
	a->accept = accept;
	f7_classes(sysroot, port, cls, sizeof(cls), a->cls);
	/* Its own words, a BadUSB's choice: only with no probe holding it. */
	maker[0] = product[0] = '\0';
	if (sys_usb_strings_safe(sysroot, port)) {
		(void)sys_line(dev,"manufacturer", maker, sizeof(maker));
		(void)sys_line(dev,"product", product, sizeof(product));
		if (strlen(maker) > F7_DSTR)
			f7_cut(maker, F7_DSTR + 1);
		if (strlen(product) > F7_DSTR)
			f7_cut(product, F7_DSTR + 1);
	}
	hold[0] = '\0';
	if (!accept) {
		tmp.n = 0;
		(void)strlcpy(tmp.port, port, sizeof(tmp.port));
		(void)f7_ifaces(&tmp, dev, take, ntake, hold, sizeof(hold));
	}
	f7_ask_words(a, false, "", cls, a->cls, maker, product, hold);
	return (0);
}

/*
 * a's words, its port, id and accept set, a Thunderbolt device's (tb)
 * or a USB one's: the facts first, its classes (cls, seen) and where
 * (" in dev.vm", or ""); its own words, maker and product, marked as its
 * claim; what removing it stops (hold); and a CAUTION, a keyboard's, a
 * disk's, or a Thunderbolt accept's (F7_CAUTION_TB).
 */
static void
f7_ask_words(struct f7_ask *a, bool tb, const char *where, const char *cls,
    const uint8_t seen[SYS_USB_SET], const char *maker,
    const char *product, const char *hold)
{
	int	n = 0;

	(void)snprintf(a->what, sizeof(a->what), "%04x:%04x  %s%s",
	    a->id >> 16, a->id & 0xffff, cls, where);
	if (maker[0] != '\0' || product[0] != '\0')
		(void)snprintf(a->says, sizeof(a->says), "says: %s%s%s", maker,
		    maker[0] != '\0' && product[0] != '\0' ? " " : "", product);
	(void)snprintf(a->ask, sizeof(a->ask), "%s %s device %.32s?",
	    a->accept ? "Accept" : "Remove", tb ? "Thunderbolt" : "USB",
	    a->port);
	a->p.ask = a->ask;
	a->p.body[n++] = a->what;
	if (a->says[0] != '\0')
		a->p.body[n++] = a->says;
	/* Either act is the owner's: the world's password, typed. */
	ans_pass_line(&a->pw, a->field, sizeof(a->field));
	a->p.field = a->field;
	a->p.key = "Enter";
	if (a->accept) {
		/* Its bridge, first come, decides what is behind it. */
		if (tb)
			a->p.body[n++] = "It can claim the cards of a device "
			    "behind it.";
		a->p.body[n] = "Type your password to accept it.";
		a->p.caution = tb ? F7_CAUTION_TB : SYS_USB_HAS(seen,
		    SYS_USB_HID) ? "a false keyboard can type commands" : NULL;
		a->p.label = "accept";
		return;
	}
	if (hold[0] != '\0') {
		(void)snprintf(a->cost, sizeof(a->cost), "Stops: %s", hold);
		a->p.body[n++] = a->cost;
	}
	a->p.body[n] = "Type your password to remove it.";
	a->p.caution = SYS_USB_HAS(seen, SYS_USB_DISK) ?
	    "unmount its disk first" : NULL;
	a->p.label = "remove";
}

void
f7_ask_fill_tb(struct f7_ask *a, const char *name, uint32_t id,
    const char *vendor, const char *device, bool accept)
{
	uint8_t		seen[SYS_USB_SET];

	memset(a, 0, sizeof(*a));
	memset(seen, 0, sizeof(seen));
	(void)strlcpy(a->port, name, sizeof(a->port));
	a->id = id;
	a->accept = accept;
	f7_ask_words(a, true, "  thunderbolt", "a PCIe link", seen, vendor,
	    device, "");
}

void
f7_ask_fill_unit(struct f7_ask *a, const char *addr, uint32_t id, int role,
    const char *link, bool accept)
{
	memset(a, 0, sizeof(*a));
	(void)strlcpy(a->port, addr, sizeof(a->port));
	a->id = id;
	a->accept = accept;
	(void)snprintf(a->what, sizeof(a->what), "%04x:%04x  %s, %s%.16s",
	    id >> 16, id & 0xffff, gpu_tb_role_word(role), link[0] != '\0' ?
	    "in thunderbolt " : "its device gone", link);
	(void)snprintf(a->ask, sizeof(a->ask), "%s %s %.16s?",
	    accept ? "Accept" : "Remove", gpu_tb_role_word(role), addr);
	a->p.ask = a->ask;
	a->p.body[0] = a->what;
	/*
	 * Its role's VM (gpu_for_role).  XXX: the design sends a NIC to
	 * dev.vm; gpu_for_role gives it to the net VM.
	 */
	(void)snprintf(a->cost, sizeof(a->cost), accept ? "Goes to: %s alone" :
	    "Stops: %s, when it has it", role == TB_ROLE_GPU ? "the egpu VM" :
	    role == TB_ROLE_NIC ? "the net VM" : "dev.vm");
	a->p.body[1] = a->cost;
	ans_pass_line(&a->pw, a->field, sizeof(a->field));
	a->p.field = a->field;
	a->p.key = "Enter";
	a->p.body[2] = accept ? "Type your password to accept it." :
	    "Type your password to remove it.";
	a->p.label = accept ? "accept" : "remove";
}

void
f7_ask_fill_vm(struct f7_ask *a, const struct bus_dev_usb *u, uint32_t id,
    bool accept)
{
	char		maker[F7_DSTR + 8], product[F7_DSTR + 8];
	char		cls[F7_CLASSES];

	memset(a, 0, sizeof(*a));
	(void)strlcpy(a->port, u->port, sizeof(a->port));
	a->id = id;
	a->accept = accept;
	/* Its classes as dev.vm read them, what its record keeps. */
	memcpy(a->cls, u->cls, sizeof(a->cls));
	f7_class_words(u->cls, NULL, cls, sizeof(cls));
	(void)strlcpy(maker, u->str[BUS_DEV_MAKER], sizeof(maker));
	(void)strlcpy(product, u->str[BUS_DEV_NAME], sizeof(product));
	if (strlen(maker) > F7_DSTR)
		f7_cut(maker, F7_DSTR + 1);
	if (strlen(product) > F7_DSTR)
		f7_cut(product, F7_DSTR + 1);
	f7_ask_words(a, false, "  in dev.vm", cls, u->cls, maker, product,
	    "");
}

enum f7_ask_do
f7_ask_key(struct f7_ask *a, enum panel_answer k, const char *utf8,
    size_t len)
{
	if (k == PANEL_CANCEL)
		return (F7_ASK_END);
	switch (ans_pass_key(&a->pw, ans_pass_answer(k), utf8, len)) {
	case ANS_PASS_DONE:
		return (F7_ASK_ACT);
	case ANS_PASS_EMPTY:
		return (F7_ASK_END);
	case ANS_PASS_DRAW:
		ans_pass_line(&a->pw, a->field, sizeof(a->field));
		return (F7_ASK_DRAW);
	default:
		return (F7_ASK_NONE);
	}
}

void
f7_ask_end(struct f7_ask *a)
{
	ans_pass_clear(&a->pw);
	ans_pass_line(&a->pw, a->field, sizeof(a->field));
}
