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

/* tb.c -- the Thunderbolt devices and domains read and let in: see tb.h. */

#define _GNU_SOURCE	/* O_PATH */

#include "lib/libsession/tb.h"
#include "lib/libsession/monitor_keys.h"	/* struct tb_rec */
#include "lib/libsession/sysfs.h"
#include "lib/libcompat/strl.h"
#include "lib/libdigest/sha256.h"

#include <dirent.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int
tb_name_ok(const char *name)
{
	const char	*route = strchr(name, '-');
	size_t		 n = strlen(name);

	if (n < 3 || n >= TB_NAME || route == NULL || route == name ||
	    strspn(name, "0123456789") != (size_t)(route - name))
		return (0);
	route++;
	return (route[0] != '\0' &&
	    strspn(route, "0123456789abcdef") == strlen(route) &&
	    strspn(route, "0") != strlen(route));
}

int
tb_parent(const char *name, char *parent, size_t len)
{
	const char		*route;
	unsigned long long	 r;
	int			 shift;

	if (!tb_name_ok(name) || strlen(route = strchr(name, '-') + 1) > 16)
		return (-1);
	r = strtoull(route, NULL, 16);
	/* The top hop: the highest byte not 0. */
	for (shift = 56; shift > 0 && (r >> shift & 0xff) == 0; shift -= 8)
		;
	r &= ~(0xffULL << shift);
	if (r == 0)
		return (1);
	return (snprintf(parent, len, "%.*s-%llx", (int)(route - 1 - name),
	    name, r) < (int)len ? 0 : -1);
}

int
tb_unit_find(const struct tb_rec *r, int role, uint16_t vendor,
    uint16_t device)
{
	size_t	i;

	if (!TB_ROLE_UNIT(role))
		return (-1);
	for (i = 0; i < r->n && i < MONITOR_TB_UNITS; i++)
		if (r->ent[i].role == role && r->ent[i].vendor == vendor &&
		    r->ent[i].device == device)
			return ((int)i);
	return (-1);
}

/*
 * The open directory as a path the sysfs readers take: through
 * /proc/self/fd, the open directory itself, never a look-up of its name
 * again.  0, or -1.
 */
static int
tb_dir(const struct tb_dev *d, char *path, size_t len)
{
	return (snprintf(path, len, "/proc/self/fd/%d", d->dir) < (int)len ?
	    0 : -1);
}

/* An id as the kernel prints it ("0x8086") into *id: 0, or -1. */
static int
tb_id(const char *dir, const char *file, uint16_t *id)
{
	unsigned long	 n;
	char		 v[16], *end;

	if (sys_line(dir, file, v, sizeof(v)) != 0)
		return (-1);
	n = strtoul(v, &end, 16);
	if (end == v || *end != '\0' || n > 0xffff)
		return (-1);
	*id = (uint16_t)n;
	return (0);
}

int
tb_open(const char *sysroot, const char *name, struct tb_dev *d)
{
	char	path[PATH_MAX], v[4];

	memset(d, 0, sizeof(*d));
	d->dir = -1;
	if (!tb_name_ok(name) || snprintf(path, sizeof(path),
	    "%s/bus/thunderbolt/devices/%s", sysroot, name) >=
	    (int)sizeof(path) || (d->dir = open(path,
	    O_PATH | O_DIRECTORY | O_CLOEXEC)) == -1)
		return (-1);
	(void)strlcpy(d->name, name, sizeof(d->name));
	if (tb_dir(d, path, sizeof(path)) != 0 ||
	    sys_line(path, "authorized", v, sizeof(v)) != 0) {
		tb_close(d);
		return (-1);
	}
	d->authorized = strcmp(v, "0") != 0;
	d->known = tb_id(path, "vendor", &d->vendor) == 0 &&
	    tb_id(path, "device", &d->device) == 0 &&
	    sys_line(path, "unique_id", d->unique_id,
	    sizeof(d->unique_id)) == 0 && d->unique_id[0] != '\0';
	(void)sys_text(path, "vendor_name", d->vendor_name,
	    sizeof(d->vendor_name));
	(void)sys_text(path, "device_name", d->device_name,
	    sizeof(d->device_name));
	return (0);
}

void
tb_close(struct tb_dev *d)
{
	if (d->dir != -1)
		(void)close(d->dir);
	d->dir = -1;
}

void
tb_each(const char *sysroot, void (*fn)(struct tb_dev *, void *), void *arg)
{
	struct tb_dev	 d;
	struct dirent	*de;
	DIR		*dp;
	char		 dir[PATH_MAX];

	if (snprintf(dir, sizeof(dir), "%s/bus/thunderbolt/devices",
	    sysroot) >= (int)sizeof(dir) || (dp = opendir(dir)) == NULL)
		return;
	while ((de = readdir(dp)) != NULL) {
		if (tb_open(sysroot, de->d_name, &d) != 0)
			continue;
		fn(&d, arg);
		tb_close(&d);
	}
	(void)closedir(dp);
}

void
tb_ident(const struct tb_dev *d, struct usb_ident *r)
{
	struct sha256_ctx	c;

	memset(r, 0, sizeof(*r));
	(void)snprintf(r->vendor, sizeof(r->vendor), "%04x", d->vendor);
	(void)snprintf(r->product, sizeof(r->product), "%04x", d->device);
	sha256_init(&c);
	sha256_update(&c, "tb", sizeof("tb"));
	sha256_update(&c, d->unique_id, strlen(d->unique_id) + 1);
	sha256_update(&c, r->vendor, strlen(r->vendor) + 1);
	sha256_update(&c, r->product, strlen(r->product) + 1);
	sha256_update(&c, d->vendor_name, strlen(d->vendor_name) + 1);
	sha256_update(&c, d->device_name, strlen(d->device_name) + 1);
	sha256_final(&c, r->id);
}

int
tb_let(struct tb_dev *d, int on)
{
	char	dir[PATH_MAX], path[PATH_MAX];

	if (tb_dir(d, dir, sizeof(dir)) != 0 || snprintf(path, sizeof(path),
	    "%s/authorized", dir) >= (int)sizeof(path)) {
		warnx("thunderbolt %s: authorized: no path", d->name);
		return (-1);
	}
	if (sys_put(path, on ? "1" : "0") != 0) {
		warn("thunderbolt %s: authorized %d", d->name, on);
		return (-1);
	}
	d->authorized = on;
	return (0);
}

/* Whether a boot_acl line names no device: its slots, commas, all empty. */
static int
tb_acl_empty(const char *acl)
{
	return (strspn(acl, ", \t") == strlen(acl));
}

int
tb_domains_safe(const char *sysroot)
{
	struct dirent	*de;
	DIR		*dp;
	char		 dir[PATH_MAX], lvl[16], dma[4], acl[1024];
	int		 n = 0, bad = 0, acl_ok;

	if (snprintf(dir, sizeof(dir), "%s/bus/thunderbolt/devices",
	    sysroot) >= (int)sizeof(dir) || (dp = opendir(dir)) == NULL)
		return (-1);
	while ((de = readdir(dp)) != NULL) {
		if (strncmp(de->d_name, "domain", 6) != 0 ||
		    snprintf(dir, sizeof(dir), "%s/bus/thunderbolt/devices/%s",
		    sysroot, de->d_name) >= (int)sizeof(dir))
			continue;
		n++;
		lvl[0] = dma[0] = '\0';
		(void)sys_line(dir, "security", lvl, sizeof(lvl));
		(void)sys_line(dir, "iommu_dma_protection", dma, sizeof(dma));
		/* No boot_acl at all: a domain whose firmware keeps none. */
		if (sys_line(dir, "boot_acl", acl, sizeof(acl)) == 0)
			acl_ok = tb_acl_empty(acl);
		else
			acl_ok = errno == ENOENT;
		/*
		 * XXX: "secure" is taken as "user": tb_let writes no key.  A
		 * key per device per world shows other worlds, as a second
		 * world's accept would key the device again.
		 */
		if ((strcmp(lvl, "user") == 0 || strcmp(lvl, "secure") == 0) &&
		    strcmp(dma, "1") == 0 && acl_ok)
			continue;
		warnx("thunderbolt %s: security %s, DMA protection %s, boot "
		    "list %s: not held", de->d_name, lvl[0] != '\0' ? lvl :
		    "unread", dma[0] != '\0' ? dma : "unread", acl_ok ?
		    "empty" : "set");
		bad = 1;
	}
	(void)closedir(dp);
	return (n == 0 ? -1 : bad);
}
