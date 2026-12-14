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

#ifndef _SESSION_MON_WIPE_H_
#define _SESSION_MON_WIPE_H_


/*
 * mon_wipe -- an approved eGPU's memory wiped before each give.  Its
 * enclosure keeps its own power, so neither a replug nor the box's power
 * off clears what a guest left there.  A card come (dev_box_arrive) or
 * back from its guest (the hold's, mon_scrub) is to check, unwiped; the
 * cycle takes and probes it, "ready"; here a scratch VM (mon_scratch),
 * the wipe VM (session_wipe_config), is given it whole with a seed of the
 * dom0's and the least it must fill, its row's floor (ops->floor); a
 * row with none measured holds the card for the boot.
 * Its VMM's VMM_EXIT_WIPED alone, before its deadline, marks the card
 * wiped (dev_one's wiped): its end sends it to the hold, and the cycle
 * takes it again, ready and wiped, an egpu disposable's (gpu_name).  Any
 * other end, or a launch that fails, holds it for the boot
 * (GPU_HELD_SETUP, ALERT_GPU_NOT_WIPED): never a wipe again and again.
 * One at a time, never blocking: the loop calls mon_wipe_tick each
 * pass, after the hand-off's.
 */

#include <sys/types.h>

#include <stddef.h>
#include <stdint.h>

#include "lib/libsession/gpu.h"
#include "lib/libsession/mon_scratch.h"
#include "kernel/wipe.h"	/* WIPE_SEED */

/*
 * A wipe's bound, from its launch: past it the VM is killed, the card
 * not wiped.  XXX: measured on no card; a fill over Thunderbolt of a
 * card's whole memory may need more.
 */
#define MON_WIPE_DEADLINE_MS	600000

/*
 * The monitor's parts, and the tests' fakes.  now: CLOCK_MONOTONIC in
 * ms.  seed: a fresh seed, 0, or -1.  floor: card g's row's wipe floor
 * (gpu_wipe_floor), 0 none.  launch: the wipe VM given card g
 * whole (monitor_give_whole) with seed and least; its VMM's pid, or -1,
 * every descriptor it held closed and the card where the failure left
 * it.  kill: SIGKILL to it.  say: a "wipe:" line.
 */
struct mon_wipe_ops {
	uint64_t	(*now)(void);
	int		(*seed)(uint8_t seed[WIPE_SEED]);
	uint64_t	(*floor)(const struct dev_box *, size_t g);
	pid_t		(*launch)(size_t g, const uint8_t seed[WIPE_SEED],
			    uint64_t least);
	void		(*kill)(pid_t);
	void		(*say)(const char *);
};

struct mon_wipe {
	const struct mon_wipe_ops	*ops;
	int			 g;		/* the card, -1 none */
	struct mon_scratch	 vm;		/* the wipe VM */
};

void	mon_wipe_init(struct mon_wipe *, const struct mon_wipe_ops *);

/*
 * Each pass: none running, the first card gpu_name names for a wipe
 * (GPU_ROLE_WIPE) given to a wipe VM; one running past
 * MON_WIPE_DEADLINE_MS, killed.  The poll's wait, at most 1000 ms.
 */
int	mon_wipe_tick(struct mon_wipe *, struct dev_box *);

/*
 * A reaped child: the wipe VM's ends it (mon_scrub_end, its exit's
 * reason), the hold next, the card wiped only for VMM_EXIT_WIPED before
 * its kill.  1 it was ours, else 0.
 */
int	mon_wipe_reaped(struct mon_wipe *, struct dev_box *, pid_t,
	    int status);

#endif /* _SESSION_MON_WIPE_H_ */
