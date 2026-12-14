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
 * tb -- the Thunderbolt domains as the kernel's thunderbolt driver shows
 * them under sysroot (/sys/bus/thunderbolt/devices).  The firmware's
 * security level "user" holds a device's PCIe tunnel until authorized is
 * written.
 */

/*
 * Whether each domain is held by the firmware: security "user" or
 * "secure", IOMMU DMA protection on, and no device on its boot list
 * (boot_acl), which the firmware connects before the dom0 runs.  0; 1
 * when one is not, each said; -1 with no domain.
 */
int	tb_domains_safe(const char *sysroot);

#endif /* _SESSION_TB_H_ */
