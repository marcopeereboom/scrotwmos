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
 * test_wipe -- the eGPU wipe's halves (kernel/wipe.c) on memory: a fill
 * checks, and every byte changed, another seed or other page numbers
 * fail it; no block tells its page's next; the proof holds for its seed
 * and at least the least, and for nothing else; -w's argument read, and
 * every bad one refused.
 */

#include "kernel/wipe.h"
#include "tally.h"

#include <stdio.h>
#include <string.h>

#define PAGES	4
#define HEX	"0123456789abcdef0123456789abcdef" \
		"0123456789abcdef0123456789abcdef"

int
main(void)
{
	static uint8_t	buf[PAGES * WIPE_PAGE];
	uint8_t		seed[WIPE_SEED], other[WIPE_SEED];
	uint8_t		proof[WIPE_PROOF], s[WIPE_SEED];
	uint64_t	least;
	size_t		i;

	tally_plan(9);
	memset(seed, 0x11, sizeof(seed));
	memcpy(other, seed, sizeof(other));
	other[WIPE_SEED - 1] = 0x12;
	wipe_fill(buf, sizeof(buf), seed, 40);
	tally_check(wipe_check(buf, sizeof(buf), seed, 40) == 0,
	    "a fill checks");
	tally_check(memcmp(buf, buf + WIPE_BLOCK, WIPE_BLOCK) != 0 &&
	    memcmp(buf, buf + WIPE_PAGE, WIPE_BLOCK) != 0,
	    "no block is its neighbor, nor the next page's");
	for (i = 0; i < sizeof(buf); i++)
		buf[i] ^= 1;
	tally_check(wipe_check(buf, sizeof(buf), seed, 40) != 0,
	    "every byte changed: the check fails");
	wipe_fill(buf, sizeof(buf), other, 40);
	tally_check(wipe_check(buf, sizeof(buf), seed, 40) != 0,
	    "a fill of another seed: the check fails");
	wipe_fill(buf, sizeof(buf), seed, 41);
	tally_check(wipe_check(buf, sizeof(buf), seed, 40) != 0,
	    "a fill at other page numbers: the check fails");

	wipe_proof(seed, 1000, proof);
	tally_check(wipe_proof_ok(seed, 1000, proof) &&
	    wipe_proof_ok(seed, 999, proof) && proof[0] == 0xe8 &&
	    proof[1] == 0x03, "the proof holds for its seed, its bytes");
	tally_check(!wipe_proof_ok(seed, 1001, proof) &&
	    !wipe_proof_ok(other, 1000, proof) &&
	    !wipe_proof_ok(seed, 0, proof),
	    "short of the least, another seed, or no least: no proof");
	proof[0] = 0xff;
	tally_check(!wipe_proof_ok(seed, 1000, proof),
	    "a proof claiming more than it proves: refused");

	tally_check(wipe_arg(HEX ":4096", s, &least) == 0 && least == 4096 &&
	    s[0] == 0x01 && s[WIPE_SEED - 1] == 0xef &&
	    wipe_arg(HEX, s, &least) != 0 &&
	    wipe_arg(HEX ":0", s, &least) != 0 &&
	    wipe_arg(HEX ":12x", s, &least) != 0 &&
	    wipe_arg("0123:4096", s, &least) != 0 &&
	    wipe_arg(HEX "0:4096", s, &least) != 0 &&
	    wipe_arg(HEX ":99999999999999999999999", s, &least) != 0,
	    "-w's argument: seed and least read; short, long, none, bad: no");
	return (tally_done());
}
