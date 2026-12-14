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

#ifndef _GUEST_WIPE_H_
#define _GUEST_WIPE_H_

/*
 * The eGPU's wipe VM's PID 1 (swm_wipe=<seed>, its VMM's -w): its card's
 * memory taken through the driver's own allocator, NVIDIA's resource
 * manager, in allocations of the card's memory alone, WIPE_ROUND bytes
 * and smaller down to WIPE_ROUND_MIN, until it gives no more; each kept
 * till the end, and mapped through the card's BAR1 only while it is
 * filled with the seed's blocks (kernel/wipe.h), so a BAR1 smaller than
 * the memory bounds no fill.  Then the card's cache written back and
 * dropped, one block of each page read back, and the proof of the bytes
 * filled written to its VMM, which alone ends the VM wiped.
 *
 * XXX: what the driver and its GSP keep for themselves (WPR2, the GSP's
 * heap, outside RM's heap) is out of the fill's reach.
 */

#include <stdint.h>

#include "kernel/wipe.h"

/* The driver's files, made by PID 1 (gnv_nodes). */
#define WIPE_CARD	"/dev/nvidia0"
#define WIPE_CTL	"/dev/nvidiactl"
/* An allocation's bytes: the first, and the least, as the driver gives less. */
#define WIPE_ROUND	(64ULL << 20)
#define WIPE_ROUND_MIN	(2ULL << 20)
/* The most allocations: 512 GiB at WIPE_ROUND. */
#define WIPE_ALLOCS	8192

/*
 * The wipe on the card, WIPE_CARD: 0 when every allocation the driver
 * gave was filled and read back and the proof written, said; -1 said.
 */
int	guest_wipe(const uint8_t seed[WIPE_SEED]);

#endif /* _GUEST_WIPE_H_ */
