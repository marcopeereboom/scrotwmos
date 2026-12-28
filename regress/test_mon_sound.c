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
 * test_mon_sound -- the onboard function's card (mon_sound.c's
 * sound_card, through mon_sound_apply) on a fake sysfs made here, its
 * links as the kernel's:
 *
 *   hda    the card the function's own (00:1f.3/sound/card0)
 *   sdw    the card its machine driver's, a SoundWire one
 *          (00:1f.3/sof_sdw/sound/card1), another function's card first
 *   other  a card of a function whose name starts as addr's
 *          (00:1f.30) is not addr's
 *   wait   with still no card, a second call does not wait again
 *   late   a card made after the wait is found, once its control node is
 *          there
 *   none   no onboard function
 *   off    the sound off: no card asked for
 *
 * A control node here is an empty file: the card's number comes back,
 * its controls not set.  sound_pcm with no control node: 0.
 */

#include "lib/libsession/helper.h"
#include "lib/libsession/mon_sound.h"
#include "regress/tally.h"

#include <sys/stat.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char	root[200];

/* root/rel a directory, its parents made: 0, or -1. */
static int
mkdirs(const char *rel)
{
	char	path[PATH_MAX], *p;

	if (snprintf(path, sizeof(path), "%s/%s", root, rel) >=
	    (int)sizeof(path))
		return (-1);
	for (p = path + strlen(root) + 1; (p = strchr(p, '/')) != NULL; p++) {
		*p = '\0';
		if (mkdir(path, 0755) != 0 && errno != EEXIST)
			return (-1);
		*p = '/';
	}
	return (mkdir(path, 0755) != 0 && errno != EEXIST ? -1 : 0);
}

/* root/rel a link to to. */
static int
link_to(const char *rel, const char *to)
{
	char	path[PATH_MAX];

	if (snprintf(path, sizeof(path), "%s/%s", root, rel) >=
	    (int)sizeof(path))
		return (-1);
	return (symlink(to, path));
}

/* A PCI function at addr, its bus/pci/devices link. */
static int
fn(const char *addr)
{
	char	rel[PATH_MAX], to[PATH_MAX];

	(void)snprintf(rel, sizeof(rel), "sys/devices/pci0000:00/%s", addr);
	(void)snprintf(to, sizeof(to), "../../../devices/pci0000:00/%s",
	    addr);
	if (mkdirs(rel) != 0)
		return (-1);
	(void)snprintf(rel, sizeof(rel), "sys/bus/pci/devices/%s", addr);
	return (link_to(rel, to));
}

/* Card n at under (beneath pci0000:00), its class/sound link. */
static int
card(int n, const char *under)
{
	char	rel[PATH_MAX], to[PATH_MAX];

	(void)snprintf(rel, sizeof(rel), "sys/devices/pci0000:00/%s/card%d",
	    under, n);
	(void)snprintf(to, sizeof(to), "../../devices/pci0000:00/%s/card%d",
	    under, n);
	if (mkdirs(rel) != 0)
		return (-1);
	(void)snprintf(rel, sizeof(rel), "sys/class/sound/card%d", n);
	return (link_to(rel, to));
}

static int
remake(void)
{
	char	cmd[sizeof(root) + 32];

	(void)snprintf(cmd, sizeof(cmd), "rm -rf %s/sys", root);
	if (system(cmd) != 0)
		return (-1);
	return (mkdirs("sys/class/sound") | mkdirs("sys/bus/pci/devices") |
	    mkdirs("dev/snd"));
}

/* Card n's control node, an empty file: 0, or -1. */
static int
control(int n)
{
	char	path[PATH_MAX];
	int	fd;

	(void)snprintf(path, sizeof(path), "%s/dev/snd/controlC%d", root, n);
	if ((fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0600)) < 0)
		return (-1);
	return (close(fd));
}

int
main(void)
{
	struct keys_settings	s;
	const char		*tmp = getenv("TMPDIR");
	char			sys[sizeof(root) + 8], dev[sizeof(root) + 8];
	char			cmd[sizeof(root) + 16];
	long			t;
	int			rv;

	tally_plan(8);
	(void)snprintf(root, sizeof(root), "%s/test_mon_sound.XXXXXX",
	    tmp != NULL && tmp[0] != '\0' ? tmp : "/var/tmp");
	if (mkdtemp(root) == NULL) {
		perror("mkdtemp");
		return (1);
	}
	(void)snprintf(sys, sizeof(sys), "%s/sys", root);
	(void)snprintf(dev, sizeof(dev), "%s/dev", root);
	memset(&s, 0, sizeof(s));
	s.sound = KEYS_SET_ON;

	rv = remake() | fn("0000:00:1f.3") | card(0, "0000:00:1f.3/sound") |
	    control(0) | control(1);
	tally_check(rv == 0 &&
	    mon_sound_apply(sys, dev, "0000:00:1f.3", &s) == 0,
	    "hda: the function's own card");

	rv = remake() | fn("0000:00:1f.3") | fn("0000:00:02.0") |
	    card(0, "0000:00:02.0/sound") |
	    card(1, "0000:00:1f.3/sof_sdw/sound");
	tally_check(rv == 0 &&
	    mon_sound_apply(sys, dev, "0000:00:1f.3", &s) == 1,
	    "sdw: the machine driver's card beneath it, not another's");

	rv = remake() | fn("0000:00:1f.3") | fn("0000:00:1f.30") |
	    card(0, "0000:00:1f.30/sound");
	tally_check(rv == 0 &&
	    mon_sound_apply(sys, dev, "0000:00:1f.3", &s) == -1,
	    "other: a function named past addr's is not addr's");

	/* As the check above left it: asked for, no card. */
	t = now_ms();
	rv = mon_sound_apply(sys, dev, "0000:00:1f.3", &s);
	tally_check(rv == -1 && now_ms() - t < 500 &&
	    mon_sound_out() == HELPER_SOUND_OUT_DEAD &&
	    mon_sound_late(sys, dev) == -1,
	    "still no card: a second change does not wait");

	rv = card(2, "0000:00:1f.3/sound");
	rv |= mon_sound_late(sys, dev) != -1;	/* its control not made yet */
	rv |= control(2);
	tally_check(rv == 0 && mon_sound_late(sys, dev) == 2 &&
	    mon_sound_out() == HELPER_SOUND_OUT_READY &&
	    mon_sound_late(sys, dev) == -1,
	    "late: a card its driver made after the wait, once");

	rv = mon_sound_apply(sys, dev, NULL, &s);
	tally_check(rv == -1 && mon_sound_out() == HELPER_SOUND_OUT_NONE &&
	    mon_sound_late(sys, dev) == -1, "none: a box with no sound");

	s.sound = KEYS_SET_OFF;
	tally_check(mon_sound_apply(sys, dev, "0000:00:1f.3", &s) == -1 &&
	    mon_sound_out() == HELPER_SOUND_OUT_OFF &&
	    mon_sound_late(sys, dev) == -1, "off: no card");

	tally_check(sound_pcm(dev, 9, 'p') == 0 && sound_pcm(dev, 9, 'c') == 0,
	    "pcm: no control node, device 0");

	(void)snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
	(void)system(cmd);
	return (tally_done());
}
