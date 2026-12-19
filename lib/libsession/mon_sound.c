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
#include <sound/tlv.h>

/* The controls read at a time; an HD Audio card has a hundred or so. */
#define SOUND_CTLS		128
/* A card given its driver probes in a work item: waited for this long. */
#define SOUND_CARD_WAIT_MS	2000
#define SOUND_CARD_STEP_MS	50

#define SOUND_MASTER_VOLUME	"Master Playback Volume"
#define SOUND_MASTER_SWITCH	"Master Playback Switch"
/*
 * A SoundWire card's (SOF's topology): no master, a PCM a path, the
 * speaker's its own volume and switch.  XXX: the headphone jack's PCM
 * ("Jack Out") is never played; F12 picks no output yet.  XXX: its
 * microphone has no "Capture Switch" or "Capture Volume": its level is
 * the card's own.
 */
#define SOUND_SPEAKER		"Speaker"
#define SOUND_SPEAKER_VOLUME	"Post Mixer Speaker Playback Volume"
#define SOUND_SPEAKER_SWITCH	"Speaker Switch"
#define SOUND_MICROPHONE	"Microphone"
#define SOUND_CAPTURE_SWITCH	"Capture Switch"
#define SOUND_CAPTURE_VOLUME	"Capture Volume"

static int	sound_switch(int, const struct snd_ctl_elem_id *, int);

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
	int				master;

	master = sound_ctl(fd, SOUND_MASTER_VOLUME, &id) == 0;
	if (!master && sound_ctl(fd, SOUND_SPEAKER_VOLUME, &id) != 0)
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
	if (sound_ctl(fd, master ? SOUND_MASTER_SWITCH :
	    SOUND_SPEAKER_SWITCH, &id) != 0) {
		if (!mute)
			return (0);
		for (i = 0; i < info.count; i++)
			v.value.integer.value[i] = lo;
		return (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v));
	}
	return (sound_switch(fd, &id, !mute));
}

/* The boolean control id on every channel, or off: 0, or -1. */
static int
sound_switch(int fd, const struct snd_ctl_elem_id *id, int on)
{
	struct snd_ctl_elem_info	info;
	struct snd_ctl_elem_value	v;
	unsigned int			i;

	memset(&info, 0, sizeof(info));
	info.id = *id;
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) != 0)
		return (-1);
	if (info.type != SNDRV_CTL_ELEM_TYPE_BOOLEAN || info.count == 0 ||
	    info.count > sizeof(v.value.integer.value) /
	    sizeof(v.value.integer.value[0])) {
		errno = EINVAL;
		return (-1);
	}
	memset(&v, 0, sizeof(v));
	v.id = *id;
	for (i = 0; i < info.count; i++)
		v.value.integer.value[i] = on != 0;
	return (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v));
}

/*
 * The value of the volume control id (lo to hi) at 0 dB, by its dB
 * table: a scale's or a min and max's.  hi when it has none, or 0 dB is
 * past its top: a codec's amp with no table is 0 dB at its top.
 */
static long
sound_unity(int fd, const struct snd_ctl_elem_id *id, long lo, long hi)
{
	struct {
		struct snd_ctl_tlv	h;
		unsigned int		w[8];
	}			t;
	long			min, step, max, v = hi;

	memset(&t, 0, sizeof(t));
	t.h.numid = id->numid;
	t.h.length = sizeof(t.w);
	if (ioctl(fd, SNDRV_CTL_IOCTL_TLV_READ, &t) != 0 || t.w[1] < 8)
		return (hi);
	min = (int)t.w[2];		/* 0.01 dB */
	switch (t.w[0]) {
	case SNDRV_CTL_TLVT_DB_SCALE:
		step = t.w[3] & SNDRV_CTL_TLVD_DB_SCALE_MASK;
		if (step > 0 && min < 0)
			v = lo + (-min + step / 2) / step;
		break;
	case SNDRV_CTL_TLVT_DB_MINMAX:
	case SNDRV_CTL_TLVT_DB_MINMAX_MUTE:
		max = (int)t.w[3];
		if (max > min && min < 0 && max > 0)
			v = lo + (hi - lo) * -min / (max - min);
		break;
	}
	return (v < lo ? lo : v > hi ? hi : v);
}

/* The volume control id at pct percent of 0 dB on every channel: 0, or -1. */
static int
sound_volume_of_unity(int fd, const struct snd_ctl_elem_id *id, int pct)
{
	struct snd_ctl_elem_info	info;
	struct snd_ctl_elem_value	v;
	long				u;
	unsigned int			i;

	memset(&info, 0, sizeof(info));
	info.id = *id;
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) != 0)
		return (-1);
	if (info.type != SNDRV_CTL_ELEM_TYPE_INTEGER || info.count == 0 ||
	    info.count > sizeof(v.value.integer.value) /
	    sizeof(v.value.integer.value[0])) {
		errno = EINVAL;
		return (-1);
	}
	u = sound_unity(fd, &info.id, info.value.integer.min,
	    info.value.integer.max);
	u = info.value.integer.min + (u - info.value.integer.min) * pct / 100;
	memset(&v, 0, sizeof(v));
	v.id = info.id;
	for (i = 0; i < info.count; i++)
		v.value.integer.value[i] = u;
	return (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v));
}

int
sound_capture(const char *devdir, int card, int on)
{
	struct snd_ctl_elem_id	id;
	char			p[PATH_MAX];
	int			fd, rv;

	if (snprintf(p, sizeof(p), "%s/snd/controlC%d", devdir, card) >=
	    (int)sizeof(p) || (fd = open(p, O_RDWR | O_CLOEXEC |
	    O_NOFOLLOW)) < 0)
		return (-1);
	rv = sound_ctl(fd, SOUND_CAPTURE_SWITCH, &id) == 0 ?
	    sound_switch(fd, &id, on) : -1;
	(void)close(fd);
	return (rv);
}

/*
 * The card number of the PCI function addr under sysroot: N, or -1.
 * Its card anywhere beneath it: an HD Audio card is the function's own
 * (addr/sound/card0), a SoundWire one its machine driver's
 * (addr/sof_sdw/sound/card0).
 */
static int
sound_card(const char *sysroot, const char *addr)
{
	char		 p[PATH_MAX], fn[PATH_MAX], at[PATH_MAX], to[PATH_MAX];
	char		*end;
	struct dirent	*d;
	DIR		*dir;
	size_t		 fl;
	long		 n;
	int		 card = -1;

	if (snprintf(p, sizeof(p), "%s/bus/pci/devices/%s", sysroot,
	    addr) >= (int)sizeof(p) || realpath(p, fn) == NULL ||
	    snprintf(p, sizeof(p), "%s/class/sound", sysroot) >=
	    (int)sizeof(p) || (dir = opendir(p)) == NULL)
		return (-1);
	fl = strlen(fn);
	while (card < 0 && (d = readdir(dir)) != NULL) {
		if (strncmp(d->d_name, "card", 4) != 0)
			continue;
		errno = 0;
		n = strtol(d->d_name + 4, &end, 10);
		if (errno != 0 || end == d->d_name + 4 || *end != '\0' ||
		    n < 0 || n >= INT_MAX || snprintf(at, sizeof(at),
		    "%s/%s", p, d->d_name) >= (int)sizeof(at) ||
		    realpath(at, to) == NULL)
			continue;
		if (strncmp(to, fn, fl) == 0 && to[fl] == '/')
			card = (int)n;
	}
	(void)closedir(dir);
	return (card);
}

/*
 * Whether a PCM's id is name: ASoC names a front end "<stream> (*)",
 * its stream's name, the id's own.
 */
static int
sound_pcm_is(const unsigned char *id, size_t len, const char *name)
{
	size_t	n = strlen(name);

	return (strnlen((const char *)id, len) < len &&
	    strncmp((const char *)id, name, n) == 0 &&
	    (id[n] == '\0' || strcmp((const char *)id + n, " (*)") == 0));
}

int
sound_pcm(const char *devdir, int card, char dir)
{
	struct snd_pcm_info	info;
	char			p[PATH_MAX];
	int			fd, dev = -1, first = -1, pick = -1;

	if (snprintf(p, sizeof(p), "%s/snd/controlC%d", devdir, card) >=
	    (int)sizeof(p) || (fd = open(p, O_RDONLY | O_CLOEXEC |
	    O_NOFOLLOW)) < 0)
		return (0);
	while (pick < 0 &&
	    ioctl(fd, SNDRV_CTL_IOCTL_PCM_NEXT_DEVICE, &dev) == 0 && dev >= 0) {
		memset(&info, 0, sizeof(info));
		info.device = (unsigned int)dev;
		info.stream = dir == 'p' ? SNDRV_PCM_STREAM_PLAYBACK :
		    SNDRV_PCM_STREAM_CAPTURE;
		if (ioctl(fd, SNDRV_CTL_IOCTL_PCM_INFO, &info) != 0)
			continue;	/* not of that stream */
		if (first < 0)
			first = dev;
		if (sound_pcm_is(info.id, sizeof(info.id), dir == 'p' ?
		    SOUND_SPEAKER : SOUND_MICROPHONE))
			pick = dev;
	}
	(void)close(fd);
	return (pick >= 0 ? pick : first >= 0 ? first : 0);
}

int
mon_sound_apply(const char *sysroot, const char *devdir, const char *addr,
    const struct keys_settings *s)
{
	struct timespec		 ts = { 0, SOUND_CARD_STEP_MS * 1000000L };
	struct snd_ctl_elem_id	 id;
	char			 p[PATH_MAX];
	int			 card, fd, i, pct;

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
	/*
	 * The microphone's level, of 0 dB: a driver starts it at its
	 * floor.  A card with no capture has none to set.
	 */
	pct = (s->mic != 0 ? s->mic : KEYS_SET_MIC_DEFAULT) - 1;
	if (sound_ctl(fd, SOUND_CAPTURE_VOLUME, &id) == 0 &&
	    sound_volume_of_unity(fd, &id, pct) != 0)
		warn("monitor: sound: card %d's capture volume", card);
	(void)close(fd);
	return (card);
}
