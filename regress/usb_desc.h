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
 * usb_desc.h -- a fake USB device's descriptors file, as the kernel
 * caches it (sysfs "descriptors"), for the tests that read a device's
 * classes (sys_usb_classes).
 */

#ifndef REGRESS_USB_DESC_H
#define REGRESS_USB_DESC_H

#include <stddef.h>

#define USB_DESC_IFACES	8	/* the most interfaces made */

/*
 * path written: a device descriptor of class dev, one configuration,
 * vendor class-specific descriptors of 255 bytes each, an interface of
 * each of the n classes in ifc, then pad zero bytes.  0, or -1.
 */
int	usb_desc_write(const char *path, unsigned int dev,
	    const unsigned char *ifc, size_t n, size_t vendor, size_t pad);

#endif
