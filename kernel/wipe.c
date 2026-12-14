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

/* wipe.c -- the eGPU's wipe, its fill, check and proof: see wipe.h. */

#include "kernel/wipe.h"
#include "lib/libcompat/hex.h"
#include "lib/libdigest/sha256.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* Little-endian n bytes of v at p. */
static void
wipe_le(uint8_t *p, uint64_t v, size_t n)
{
	size_t	i;

	for (i = 0; i < n; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

/* Block b of page page: SHA-256 of the seed, the page and the block. */
static void
wipe_block(const uint8_t seed[WIPE_SEED], uint64_t page, uint32_t b,
    uint8_t out[WIPE_BLOCK])
{
	struct sha256_ctx	c;
	uint8_t			n[12];

	wipe_le(n, page, 8);
	wipe_le(n + 8, b, 4);
	sha256_init(&c);
	sha256_update(&c, seed, WIPE_SEED);
	sha256_update(&c, n, sizeof(n));
	sha256_final(&c, out);
}

/* The block of page page its check reads: block UINT32_MAX's first word. */
static uint32_t
wipe_pick(const uint8_t seed[WIPE_SEED], uint64_t page)
{
	uint8_t	h[WIPE_BLOCK];

	wipe_block(seed, page, UINT32_MAX, h);
	return ((uint32_t)(h[0] | h[1] << 8 | h[2] << 16 |
	    (uint32_t)h[3] << 24) % (WIPE_PAGE / WIPE_BLOCK));
}

void
wipe_fill(uint8_t *buf, size_t len, const uint8_t seed[WIPE_SEED],
    uint64_t first_page)
{
	size_t		p;
	uint32_t	b;

	for (p = 0; p < len / WIPE_PAGE; p++)
		for (b = 0; b < WIPE_PAGE / WIPE_BLOCK; b++)
			wipe_block(seed, first_page + p, b,
			    buf + p * WIPE_PAGE + (size_t)b * WIPE_BLOCK);
}

int
wipe_check(const volatile uint8_t *buf, size_t len,
    const uint8_t seed[WIPE_SEED], uint64_t first_page)
{
	uint8_t		want[WIPE_BLOCK];
	size_t		p, i;
	uint32_t	b;
	int		bad = 0;

	for (p = 0; p < len / WIPE_PAGE; p++) {
		b = wipe_pick(seed, first_page + p);
		wipe_block(seed, first_page + p, b, want);
		for (i = 0; i < WIPE_BLOCK; i++)
			bad |= buf[p * WIPE_PAGE + (size_t)b * WIPE_BLOCK + i] ^
			    want[i];
	}
	return (bad == 0 ? 0 : -1);
}

void
wipe_proof(const uint8_t seed[WIPE_SEED], uint64_t filled,
    uint8_t proof[WIPE_PROOF])
{
	struct sha256_ctx	c;

	wipe_le(proof, filled, 8);
	sha256_init(&c);
	sha256_update(&c, "swm-wipe", 8);
	sha256_update(&c, seed, WIPE_SEED);
	sha256_update(&c, proof, 8);
	sha256_final(&c, proof + 8);
}

int
wipe_proof_ok(const uint8_t seed[WIPE_SEED], uint64_t least,
    const uint8_t proof[WIPE_PROOF])
{
	uint8_t		want[WIPE_PROOF];
	uint64_t	filled = 0;
	int		i;

	for (i = 7; i >= 0; i--)
		filled = filled << 8 | proof[i];
	wipe_proof(seed, filled, want);
	return (filled >= least && least > 0 &&
	    memcmp(want, proof, WIPE_PROOF) == 0);
}

int
wipe_arg(const char *s, uint8_t seed[WIPE_SEED], uint64_t *least)
{
	const char		*p;
	char			*end;
	unsigned long long	 v;

	if ((p = hex_decode(s, seed, WIPE_SEED)) == NULL || *p != ':' ||
	    p[1] < '1' || p[1] > '9')
		return (-1);
	errno = 0;
	v = strtoull(p + 1, &end, 10);
	if (errno != 0 || *end != '\0')
		return (-1);
	*least = v;
	return (0);
}
