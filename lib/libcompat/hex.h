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

#ifndef _COMPAT_HEX_H_
#define _COMPAT_HEX_H_

/*
 * Bytes as lowercase hex digits, and back, two digits a byte.  XXX: the
 * same encode is copied in sha256_tohex (libdigest), keys.c, keys_place.c,
 * dmcrypt.c, net_wifi.c and wl_f9.c; fold them into this one.
 */

#include <stddef.h>
#include <stdint.h>

/*
 * n bytes from the 2n lowercase hex digits at s into out: s past them,
 * or NULL (a digit short, or not lowercase hex).
 */
const char	*hex_decode(const char *s, uint8_t *out, size_t n);
/* n bytes at in as 2n lowercase hex digits and a NUL into out. */
void	hex_encode(const uint8_t *in, size_t n, char *out);

#endif /* _COMPAT_HEX_H_ */
