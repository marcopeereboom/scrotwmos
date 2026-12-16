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
 * mon_sound.c -- the onboard sound as the world's settings say
 * (mon_sound.h).
 */

#include "lib/libsession/mon_sound.h"

#include <sys/ioctl.h>

#include <dirent.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sound/asound.h>

/* The controls read at a time; an HD Audio card has a hundred or so. */
#define SOUND_CTLS		128
/* A card given its driver probes in a work item: waited for this long. */
#define SOUND_CARD_WAIT_MS	2000
#define SOUND_CARD_STEP_MS	50

#define SOUND_MASTER_VOLUME	"Master Playback Volume"
#define SOUND_MASTER_SWITCH	"Master Playback Switch"

/* The mixer control named name, index 0, into *id: 0, or -1 (ENOENT). */
static int
sound_ctl(int fd, const char *name, struct snd_ctl_elem_id *id)
{
	struct snd_ctl_elem_id		ids[SOUND_CTLS];
	struct snd_ctl_elem_list	l;
	unsigned int			i, off = 0;

	do {
		memset(&l, 0, sizeof(l));
		l.offset = off;
		l.space = SOUND_CTLS;
		l.pids = ids;
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l) != 0)
			return (-1);
		for (i = 0; i < l.used; i++)
			if (ids[i].iface == SNDRV_CTL_ELEM_IFACE_MIXER &&
			    ids[i].index == 0 && strncmp((char *)ids[i].name,
			    name, sizeof(ids[i].name)) == 0) {
				*id = ids[i];
				return (0);
			}
		off += l.used;
	} while (l.used > 0 && off < l.count);
	errno = ENOENT;
	return (-1);
}

int
sound_master(int fd, int pct, int mute)
{
	struct snd_ctl_elem_info	info;
	struct snd_ctl_elem_value	v;
	struct snd_ctl_elem_id		id;
	long				lo, hi;
	unsigned int			i;

	if (sound_ctl(fd, SOUND_MASTER_VOLUME, &id) != 0)
		return (-1);
	memset(&info, 0, sizeof(info));
	info.id = id;
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) != 0)
		return (-1);
	if (info.type != SNDRV_CTL_ELEM_TYPE_INTEGER || info.count == 0 ||
	    info.count > sizeof(v.value.integer.value) /
	    sizeof(v.value.integer.value[0])) {
		errno = EINVAL;
		return (-1);
	}
	lo = info.value.integer.min;
	hi = info.value.integer.max;
	memset(&v, 0, sizeof(v));
	v.id = id;
	for (i = 0; i < info.count; i++)
		v.value.integer.value[i] = lo + (hi - lo) * pct / 100;
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v) != 0)
		return (-1);
	/* A codec with no master switch mutes at the volume's floor. */
	if (sound_ctl(fd, SOUND_MASTER_SWITCH, &id) != 0) {
		if (!mute)
			return (0);
		for (i = 0; i < info.count; i++)
			v.value.integer.value[i] = lo;
		return (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v));
	}
	memset(&info, 0, sizeof(info));
	info.id = id;
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) != 0)
		return (-1);
	if (info.type != SNDRV_CTL_ELEM_TYPE_BOOLEAN || info.count == 0 ||
	    info.count > sizeof(v.value.integer.value) /
	    sizeof(v.value.integer.value[0])) {
		errno = EINVAL;
		return (-1);
	}
	memset(&v, 0, sizeof(v));
	v.id = id;
	for (i = 0; i < info.count; i++)
		v.value.integer.value[i] = !mute;
	return (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v));
}

/* The card number of the PCI function addr under sysroot: N, or -1. */
static int
sound_card(const char *sysroot, const char *addr)
{
	char		 p[PATH_MAX], *end;
	struct dirent	*d;
	DIR		*dir;
	long		 n;
	int		 card = -1;

	if (snprintf(p, sizeof(p), "%s/bus/pci/devices/%s/sound", sysroot,
	    addr) >= (int)sizeof(p) || (dir = opendir(p)) == NULL)
		return (-1);
	while (card < 0 && (d = readdir(dir)) != NULL) {
		if (strncmp(d->d_name, "card", 4) != 0)
			continue;
		errno = 0;
		n = strtol(d->d_name + 4, &end, 10);
		if (errno == 0 && end != d->d_name + 4 && *end == '\0' &&
		    n >= 0 && n < INT_MAX)
			card = (int)n;
	}
	(void)closedir(dir);
	return (card);
}

int
mon_sound_apply(const char *sysroot, const char *devdir, const char *addr,
    const struct keys_settings *s)
{
	struct timespec	 ts = { 0, SOUND_CARD_STEP_MS * 1000000L };
	char		 p[PATH_MAX];
	int		 card, fd, i, pct;

	if (addr == NULL || s->sound == KEYS_SET_OFF)
		return (-1);
	/* Just given its driver: its card a moment later. */
	for (i = 0; (card = sound_card(sysroot, addr)) < 0 &&
	    i < SOUND_CARD_WAIT_MS / SOUND_CARD_STEP_MS; i++)
		(void)nanosleep(&ts, NULL);
	if (card < 0) {
		warnx("monitor: sound: %s has no card", addr);
		return (-1);
	}
	if (snprintf(p, sizeof(p), "%s/snd/controlC%d", devdir, card) >=
	    (int)sizeof(p) || (fd = open(p, O_RDWR | O_CLOEXEC |
	    O_NOFOLLOW)) < 0) {
		warn("monitor: sound: card %d's control", card);
		return (card);
	}
	pct = (s->volume != 0 ? s->volume : KEYS_SET_VOLUME_DEFAULT) - 1;
	if (sound_master(fd, pct, s->mute == KEYS_SET_ON) != 0)
		warn("monitor: sound: card %d's master", card);
	else
		warnx("monitor: sound: card %d set", card);
	(void)close(fd);
	return (card);
}
