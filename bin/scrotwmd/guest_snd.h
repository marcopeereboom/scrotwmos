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

#ifndef GUEST_SND_H
#define GUEST_SND_H

#include <stdint.h>

/*
 * The VMM's sound card (vmm/virtio_snd.c) made the session's user's: each
 * control and PCM node of it in snd (/dev/snd), 0600, by its driver in
 * cls (/sys/class/sound); what is done to each node said.  A card a VM
 * holds itself, its GPU's or a USB one, is left root's.  How many given.
 */
int	gsnd_nodes(int snd, int cls, uint32_t uid, uint32_t gid);

#endif /* GUEST_SND_H */
