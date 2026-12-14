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

/* mon_wipe.c -- an approved eGPU's memory wiped: see mon_wipe.h. */

#include "lib/libsession/mon_wipe.h"
#include "lib/libsession/mon_scrub.h"
#include "lib/libsession/alert.h"
#include "vmm/vmm_exit.h"

#include <sys/wait.h>

#include <stdio.h>
#include <string.h>

void
mon_wipe_init(struct mon_wipe *w, const struct mon_wipe_ops *ops)
{
	memset(w, 0, sizeof(*w));
	w->ops = ops;
	w->g = -1;
	mon_scratch_init(&w->vm);
}

static void
say(const struct mon_wipe *w, const struct dev_box *box, const char *what)
{
	char	line[160];

	if (w->ops->say == NULL)
		return;
	(void)snprintf(line, sizeof(line), "wipe: %s: %s",
	    box->fn[box->g[w->g].fi].addr, what);
	w->ops->say(line);
}

int
mon_wipe_tick(struct mon_wipe *w, struct dev_box *box)
{
	uint8_t		seed[WIPE_SEED];
	uint64_t	now = w->ops->now(), least;
	int		g, wait;
	uint8_t		hand;

	if (w->vm.pid != -1) {
		if (mon_scratch_due(&w->vm, now, MON_WIPE_DEADLINE_MS, &wait)) {
			say(w, box, "past its deadline: killed, not wiped");
			session_kill_once(w->vm.pid, &w->vm.killed,
			    w->ops->kill);
		}
		return (wait);
	}
	if ((g = gpu_name(box, GPU_ROLE_WIPE)) < 0 || w->ops->seed(seed) != 0)
		return (1000);
	w->g = g;
	if ((least = w->ops->floor(box, (size_t)g)) == 0) {
		mon_scrub_end(box, (size_t)g, GPU_HELD_SETUP, 0,
		    ALERT_GPU_NOT_WIPED);
		say(w, box, "no wipe floor for its row: held");
		return (1000);
	}
	if (mon_scratch_start(&w->vm, w->ops->launch((size_t)g, seed, least),
	    now) != 0) {
		/*
		 * Held for the boot, never a launch again and again; unless
		 * the give's gate held it already, with its own reason.
		 */
		hand = box->g[g].hand;
		if (hand == GPU_HAND_READY || hand == GPU_HAND_IN_USE)
			mon_scrub_end(box, (size_t)g, GPU_HELD_SETUP, 0,
			    ALERT_GPU_NOT_WIPED);
		say(w, box, "the wipe VM's launch failed: held");
		return (1000);
	}
	say(w, box, "the wipe VM started");
	return (1000);
}

int
mon_wipe_reaped(struct mon_wipe *w, struct dev_box *box, pid_t pid,
    int status)
{
	uint32_t	alert;
	int		why, check, killed, wiped;

	if (!mon_scratch_reaped(&w->vm, pid, &killed))
		return (0);
	wiped = !killed && WIFEXITED(status) &&
	    WEXITSTATUS(status) == VMM_EXIT_WIPED;
	why = mon_scrub_end_why(status, &check, &alert);
	/*
	 * The card to the hold, as any VM's at its end; one not wiped held
	 * for the boot after it, never a wipe again and again.
	 */
	if (!wiped && why == GPU_HELD_NONE) {
		why = GPU_HELD_SETUP;
		alert = ALERT_GPU_NOT_WIPED;
	}
	mon_scrub_end(box, (size_t)w->g, why, check, alert);
	box->g[w->g].wiped = (uint8_t)wiped;
	say(w, box, wiped ? "wiped" : "not wiped: held");
	return (1);
}
