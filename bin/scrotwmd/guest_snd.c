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
 * guest_snd -- a VM's sound card given to its user (guest_snd.h).
 *
 * The guest's kernel makes the card's nodes root's, 0600: ALSA names no
 * mode for them, and the guest has no udev to change it.  PipeWire runs
 * as the session's user (sound.h), so PID 1 gives it the nodes before
 * the root's first code runs, as it gives the render node (guest_gpu.h).
 */

#include "bin/scrotwmd/guest_snd.h"
#include "bin/scrotwmd/guest.h"
#include "bin/scrotwmd/guest_node.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define GSND_MAJOR	116	/* include/sound/core.h CONFIG_SND_MAJOR */
#define GSND_MINORS	(1U << 20)
#define GSND_DRIVER	"virtio_snd"
#define GSND_LINE	128

/* The card of a control or PCM node's name, or -1 for another's. */
static int
node_card(const char *name)
{
	unsigned int	c, d;
	char		dir;
	int		n = 0;

	if (sscanf(name, "controlC%3u%n", &c, &n) == 1 && n > 0 &&
	    name[n] == '\0')
		return ((int)c);
	n = 0;
	if (sscanf(name, "pcmC%3uD%3u%c%n", &c, &d, &dir, &n) == 3 && n > 0 &&
	    name[n] == '\0' && (dir == 'p' || dir == 'c'))
		return ((int)c);
	return (-1);
}

/* Whether card c's driver is the VMM's device's. */
static int
card_ours(int cls, int c)
{
	char		p[32], to[PATH_MAX];
	const char	*b;
	ssize_t		n;

	(void)snprintf(p, sizeof(p), "card%d/device/driver", c);
	if ((n = readlinkat(cls, p, to, sizeof(to) - 1)) <= 0)
		return (0);
	to[n] = '\0';
	b = strrchr(to, '/');
	return (strcmp(b != NULL ? b + 1 : to, GSND_DRIVER) == 0);
}

int
gsnd_nodes(int snd, int cls, uint32_t uid, uint32_t gid)
{
	const struct guest_node	 w = { GSND_MAJOR, 0, GSND_MINORS, uid, gid };
	const char		*what;
	struct dirent		*e;
	DIR			*d;
	char			 line[GSND_LINE];
	int			 dfd, c, rv, n = 0;

	if ((dfd = openat(snd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC)) ==
	    -1 || (d = fdopendir(dfd)) == NULL) {
		(void)snprintf(line, sizeof(line), "sound: /dev/snd not "
		    "read: errno %d\n", errno);
		guest_say(line);
		if (dfd != -1)
			(void)close(dfd);
		return (0);
	}
	while ((e = readdir(d)) != NULL) {
		if ((c = node_card(e->d_name)) < 0)
			continue;
		if (!card_ours(cls, c)) {
			/* XXX: a USB or HDMI card the VM holds plays nothing. */
			(void)snprintf(line, sizeof(line), "sound: %.32s "
			    "left alone: not the VMM's card\n", e->d_name);
			guest_say(line);
			continue;
		}
		rv = guest_node_give(snd, e->d_name, &w, &what);
		if (rv == 0) {
			(void)snprintf(line, sizeof(line), "sound: %.32s "
			    "given to uid %u, 0600\n", e->d_name, uid);
			n++;
		} else if (rv == GUEST_NODE_NOT)
			(void)snprintf(line, sizeof(line), "sound: %.32s "
			    "left alone: not a sound node\n", e->d_name);
		else
			(void)snprintf(line, sizeof(line), "sound: %.32s %s: "
			    "errno %d\n", e->d_name, what, errno);
		guest_say(line);
	}
	(void)closedir(d);
	return (n);
}
