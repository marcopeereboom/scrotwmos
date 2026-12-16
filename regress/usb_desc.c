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

#include "regress/usb_desc.h"

#include <stdio.h>
#include <string.h>

/* USB 2.0, 9.6: each descriptor its length, then its type. */
#define DEV_LEN		18
#define DEV_CLASS	4
#define CONF_LEN	9
#define CONF_IFACES	4
#define IF_LEN		9
#define IF_NUMBER	2
#define IF_CLASS	5
#define VENDOR_LEN	255
#define DT_DEVICE	0x01
#define DT_CONFIG	0x02
#define DT_INTERFACE	0x04
#define DT_CS_IFACE	0x24	/* a class's own, as UVC's and CDC's */

/* n bytes of b onto f: 0, or -1. */
static int
put(FILE *f, const unsigned char *b, size_t n)
{
	return (fwrite(b, 1, n, f) == n ? 0 : -1);
}

int
usb_desc_write(const char *path, unsigned int dev, const unsigned char *ifc,
    size_t n, size_t vendor, size_t pad)
{
	unsigned char	d[VENDOR_LEN];
	FILE		*f;
	size_t		i;
	int		rv = 0;

	if (n > USB_DESC_IFACES || (f = fopen(path, "w")) == NULL)
		return (-1);
	memset(d, 0, sizeof(d));
	d[0] = DEV_LEN;
	d[1] = DT_DEVICE;
	d[DEV_CLASS] = (unsigned char)dev;
	rv |= put(f, d, DEV_LEN);
	memset(d, 0, sizeof(d));
	d[0] = CONF_LEN;
	d[1] = DT_CONFIG;
	d[CONF_IFACES] = (unsigned char)n;
	rv |= put(f, d, CONF_LEN);
	memset(d, 0, sizeof(d));
	d[0] = VENDOR_LEN;
	d[1] = DT_CS_IFACE;
	for (i = 0; i < vendor; i++)
		rv |= put(f, d, VENDOR_LEN);
	for (i = 0; i < n; i++) {
		memset(d, 0, sizeof(d));
		d[0] = IF_LEN;
		d[1] = DT_INTERFACE;
		d[IF_NUMBER] = (unsigned char)i;
		d[IF_CLASS] = ifc[i];
		rv |= put(f, d, IF_LEN);
	}
	memset(d, 0, sizeof(d));
	for (; pad > 0; pad -= i) {
		i = pad < sizeof(d) ? pad : sizeof(d);
		rv |= put(f, d, i);
	}
	if (fclose(f) != 0)
		rv = -1;
	return (rv);
}
