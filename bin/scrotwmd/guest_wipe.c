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

/* guest_wipe.c -- the eGPU's wipe VM's PID 1: see guest_wipe.h. */

#include "bin/scrotwmd/guest.h"
#include "bin/scrotwmd/guest_wipe.h"

#include <sys/io.h>
#include <sys/mman.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <xf86drm.h>

/*
 * The card's node: NVIDIA's driver, built in, made it before PID 1 ran
 * (its probe an initcall's), or never.
 */
#define WIPE_CARD	"/dev/dri/card0"
/* The most buffers: WIPE_BUF bytes each, 256 GiB in all. */
#define WIPE_BUFS	4096
/* A buffer's shape: WIPE_BUF bytes at 32 bits a pixel. */
#define WIPE_BUF_W	4096
#define WIPE_BUF_BPP	32

/* Buffer handle's WIPE_BUF bytes mapped, or MAP_FAILED. */
static void *
wipe_map(int card, uint32_t handle)
{
	struct drm_mode_map_dumb	md;

	memset(&md, 0, sizeof(md));
	md.handle = handle;
	if (drmIoctl(card, DRM_IOCTL_MODE_MAP_DUMB, &md) != 0)
		return (MAP_FAILED);
	return (mmap(NULL, WIPE_BUF, PROT_READ | PROT_WRITE, MAP_SHARED, card,
	    (off_t)md.offset));
}

/* The proof of filled bytes for seed to its VMM (WIPE_PORT): 0, or -1. */
static int
wipe_prove(const uint8_t seed[WIPE_SEED], uint64_t filled)
{
	uint8_t	proof[WIPE_PROOF];
	size_t	i;

	wipe_proof(seed, filled, proof);
	if (ioperm(WIPE_PORT, 1, 1) != 0)
		return (-1);
	for (i = 0; i < sizeof(proof); i++)
		outb(proof[i], WIPE_PORT);
	return (0);
}

int
guest_wipe(const uint8_t seed[WIPE_SEED])
{
	static uint32_t			 handle[WIPE_BUFS];
	struct drm_mode_create_dumb	 cd;
	char				 line[128];
	uint8_t				*map;
	size_t				 n, b;
	int				 card;

	if ((card = open(WIPE_CARD, O_RDWR | O_CLOEXEC)) < 0) {
		guest_say("wipe: no " WIPE_CARD "\n");
		return (-1);
	}
	/* Every buffer the driver gives, filled, each kept till the end. */
	for (n = 0; n < WIPE_BUFS; n++) {
		memset(&cd, 0, sizeof(cd));
		cd.width = WIPE_BUF_W;
		cd.height = WIPE_BUF / (WIPE_BUF_W * WIPE_BUF_BPP / 8);
		cd.bpp = WIPE_BUF_BPP;
		if (drmIoctl(card, DRM_IOCTL_MODE_CREATE_DUMB, &cd) != 0) {
			if (errno == ENOMEM || errno == ENOSPC)
				break;
			guest_say("wipe: a buffer not made\n");
			return (-1);
		}
		handle[n] = cd.handle;
		/* Each its own WIPE_BUF bytes, no more: none left unfilled. */
		if (cd.size != WIPE_BUF ||
		    (map = wipe_map(card, cd.handle)) == MAP_FAILED) {
			guest_say("wipe: a buffer not its size, or not "
			    "mapped\n");
			return (-1);
		}
		wipe_fill(map, WIPE_BUF, seed, (uint64_t)n * (WIPE_BUF /
		    WIPE_PAGE));
		(void)munmap(map, WIPE_BUF);
	}
	if (n == 0 || n == WIPE_BUFS) {
		guest_say(n == 0 ? "wipe: the driver gave no buffer\n" :
		    "wipe: more buffers than WIPE_BUFS\n");
		return (-1);
	}
	/* Then each read back, one block of each page. */
	for (b = 0; b < n; b++) {
		if ((map = wipe_map(card, handle[b])) == MAP_FAILED ||
		    wipe_check(map, WIPE_BUF, seed, (uint64_t)b * (WIPE_BUF /
		    WIPE_PAGE)) != 0) {
			guest_say("wipe: a page read back is not its fill\n");
			return (-1);
		}
		(void)munmap(map, WIPE_BUF);
	}
	(void)snprintf(line, sizeof(line), "wipe: %zu MiB filled and read "
	    "back\n", n * (WIPE_BUF >> 20));
	guest_say(line);
	if (wipe_prove(seed, (uint64_t)n * WIPE_BUF) != 0) {
		guest_say("wipe: the proof's port not had\n");
		return (-1);
	}
	return (0);
}
