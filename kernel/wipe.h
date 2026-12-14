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

#ifndef _KERNEL_WIPE_H_
#define _KERNEL_WIPE_H_

/*
 * wipe -- the eGPU's wipe, the guest's and its VMM's halves.  The guest
 * (bin/scrotwmd/guest_wipe.c) fills its card's memory, each page of
 * WIPE_PAGE bytes with blocks of SHA-256 of the dom0's seed, the page's
 * number and the block's, so no block tells another; it reads one block
 * of each page back, and writes its proof, the bytes it filled and
 * wipe_proof's digest of them and the seed, to WIPE_PORT.  Its VMM (-w,
 * vmm/main.c), with the seed and the least it may fill, checks the proof
 * and ends with VMM_EXIT_WIPED, the one end the monitor counts as wiped:
 * a guest that crashed, panicked or rebooted writes none.  The seed is
 * no secret: the card it is meant to defeat sees the guest's memory.
 */

#include <stddef.h>
#include <stdint.h>

#define WIPE_SEED	32
#define WIPE_PAGE	(64U << 10)
#define WIPE_BLOCK	32		/* one SHA-256 */
/* The proof's port and its bytes (wipe_proof). */
#define WIPE_PORT	0x610
#define WIPE_PROOF	(8 + 32)

/*
 * len bytes at buf (a multiple of WIPE_PAGE), page first_page on, filled
 * with their blocks; and checked: the one block of each page its seed and
 * number pick, 0 when each matches, else -1.
 */
void	wipe_fill(uint8_t *buf, size_t len, const uint8_t seed[WIPE_SEED],
	    uint64_t first_page);
int	wipe_check(const volatile uint8_t *buf, size_t len,
	    const uint8_t seed[WIPE_SEED], uint64_t first_page);

/*
 * The proof of filled bytes for seed: filled, eight bytes little-endian,
 * then SHA-256 of "swm-wipe", the seed and those eight bytes.
 */
void	wipe_proof(const uint8_t seed[WIPE_SEED], uint64_t filled,
	    uint8_t proof[WIPE_PROOF]);
/* Whether proof is seed's for at least least bytes: 1 or 0. */
int	wipe_proof_ok(const uint8_t seed[WIPE_SEED], uint64_t least,
	    const uint8_t proof[WIPE_PROOF]);

/*
 * -w's argument, the seed in lowercase hex (hex_decode), a colon, the
 * least bytes the wipe must fill in decimal, all of it: 0 with seed and
 * *least, or -1.
 */
int	wipe_arg(const char *s, uint8_t seed[WIPE_SEED], uint64_t *least);

#endif /* _KERNEL_WIPE_H_ */
