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
 * memory filled through the driver's own allocator, NVIDIA's DRM dumb
 * buffers of WIPE_BUF bytes until it gives no more, with the seed's
 * blocks (kernel/wipe.h), then one block of each page read back, then
 * the proof of the bytes filled written to its VMM, which alone ends
 * the VM wiped.
 *
 * XXX: proved on no card yet: that the buffers are the card's memory and
 * not the guest's, how much of it the driver and its GSP keep for
 * themselves (WPR2, its heap), out of the fill's reach, and the time a
 * fill takes over Thunderbolt.
 */

#include <stdint.h>

#include "kernel/wipe.h"

#define WIPE_BUF	(64U << 20)

/*
 * The wipe on the card DRM gives, /dev/dri/card0: 0 when every buffer
 * the driver gave was filled and read back and the proof written, said;
 * -1 said.
 */
int	guest_wipe(const uint8_t seed[WIPE_SEED]);

#endif /* _GUEST_WIPE_H_ */
