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

/* tb.c -- the Thunderbolt domains read: see tb.h. */

#include "lib/libsession/tb.h"
#include "lib/libsession/sysfs.h"

#include <dirent.h>
#include <err.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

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
