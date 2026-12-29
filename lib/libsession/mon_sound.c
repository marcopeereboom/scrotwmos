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

#include "lib/libcompat/strl.h"
#include "lib/libsession/helper.h"	/* HELPER_SOUND_OUT_* */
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
 * ("Jack Out") is never played; F12 picks no output yet.  Its
 * microphone's switch and volume are its codec's (sound_mic).
 */
#define SOUND_SPEAKER		"Speaker"
#define SOUND_SPEAKER_VOLUME	"Post Mixer Speaker Playback Volume"
#define SOUND_SPEAKER_SWITCH	"Speaker Switch"
#define SOUND_MICROPHONE	"Microphone"
#define SOUND_CAPTURE_SWITCH	"Capture Switch"
#define SOUND_CAPTURE_VOLUME	"Capture Volume"
#define SOUND_AMP_CHANNELS	"RX Channel Select"

/*
 * The SoundWire speaker amps their driver starts muted (its mute, FU21
 * or FU06, 1 in its register defaults): part, the machine driver's
 * prefix, numbered an amp ("rt1316-1", "rt1316-2") or, one in its codec,
 * bare; and sw, the switches after it.  An amp not here, or here and not
 * on the card, is left as it is.  XXX: a cs42l43's speaker needs its
 * inputs routed too, and is not here.
 */
#define SOUND_AMP_MAX		2	/* a side each */
static const struct sound_amp {
	const char	*part;
	int		 numbered;
	const char	*sw[2];
} sound_amp[] = {
	{ "rt1316", 1, { "DAC Switch", NULL } },
	{ "rt1318", 1, { "DAC Switch", NULL } },
	{ "rt1320", 1, { "OT23 L Switch", "OT23 R Switch" } },
	{ "rt712", 0, { "OT23 L Switch", "OT23 R Switch" } },
};

/*
 * The SoundWire microphones, which their driver starts muted: name, the
 * machine driver's prefix and the codec's unit, before "Capture Switch"
 * and "Capture Volume"; part, the prefix alone, before each input the
 * codec records from and the microphone it is set to.  As ALSA's UCM
 * profiles set them.  XXX: a rt715's, a rt1320's and a cs42l43's
 * microphones have controls of other shapes, and are not here.  At 0 dB
 * they are close to silent, as they come with no gain before the volume:
 * their full level is SOUND_MIC_GAIN above it, as UCM has most of them.
 */
#define SOUND_MIC_INPUTS	4
#define SOUND_MIC_GAIN		1800	/* 0.01 dB */
static const struct sound_mic {
	const char	*name;
	const char	*part;
	struct {
		const char	*mux;
		const char	*item;
	}		 in[SOUND_MIC_INPUTS];
} sound_mic[] = {
	{ "rt712-dmic FU1E", "rt712-dmic", { { "ADC 25 Mux", "DMIC1" } } },
	{ "rt713-dmic FU1E", "rt713-dmic", { { "ADC 25 Mux", "DMIC1" } } },
	{ "rt712 FU1E", "rt712", { { "ADC 0A Mux", "DMIC1" },
	    { "ADC 0B Mux", "DMIC2" } } },
	{ "rt713 FU1E", "rt713", { { "ADC 0A Mux", "DMIC1" },
	    { "ADC 0B Mux", "DMIC2" } } },
	{ "rt714 FU02", "rt714", { { "ADC 22 Mux", "DMIC3" },
	    { "ADC 23 Mux", "DMIC4" } } },
	{ "rt721 FU1E", "rt721", { { "ADC 07 R Mux", "DMIC1 FE" },
	    { "ADC 07 L Mux", "DMIC1 RE" }, { "ADC 10 R Mux", "DMIC2 FE" },
	    { "ADC 10 L Mux", "DMIC2 RE" } } },
	{ "rt722 FU1E", "rt722", { { "ADC 24 Mux", "DMIC1" },
	    { "ADC 25 Mux", "DMIC2" } } },
};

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

/* The enumerated control id to its item named item, every channel: 0, or -1. */
static int
sound_item(int fd, const struct snd_ctl_elem_id *id, const char *item)
{
	struct snd_ctl_elem_info	info;
	struct snd_ctl_elem_value	v;
	unsigned int			i, k = 0;

	do {
		memset(&info, 0, sizeof(info));
		info.id = *id;
		info.value.enumerated.item = k;
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) != 0)
			return (-1);
		if (info.type != SNDRV_CTL_ELEM_TYPE_ENUMERATED ||
		    info.count == 0 || info.count >
		    sizeof(v.value.enumerated.item) /
		    sizeof(v.value.enumerated.item[0]) ||
		    k >= info.value.enumerated.items) {
			errno = EINVAL;
			return (-1);
		}
		k++;
	} while (strncmp(info.value.enumerated.name, item,
	    sizeof(info.value.enumerated.name)) != 0);
	memset(&v, 0, sizeof(v));
	v.id = *id;
	for (i = 0; i < info.count; i++)
		v.value.enumerated.item[i] = k - 1;
	return (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v));
}

/* The control ctl of a's amp n (from 1) on fd into *id: 0, or -1 (ENOENT). */
static int
sound_amp_ctl(int fd, const struct sound_amp *a, int n, const char *ctl,
    struct snd_ctl_elem_id *id)
{
	char	name[sizeof(id->name)];

	if (a->numbered)
		(void)snprintf(name, sizeof(name), "%s-%d %s", a->part, n, ctl);
	else
		(void)snprintf(name, sizeof(name), "%s %s", a->part, ctl);
	return (sound_ctl(fd, name, id));
}

int
sound_amps(const char *devdir, int card)
{
	const struct sound_amp	*a;
	struct snd_ctl_elem_id	 id;
	char			 p[PATH_MAX];
	size_t			 i, k;
	int			 fd, n, on, pair, rv = 0;

	if (snprintf(p, sizeof(p), "%s/snd/controlC%d", devdir, card) >=
	    (int)sizeof(p) || (fd = open(p, O_RDWR | O_CLOEXEC |
	    O_NOFOLLOW)) < 0)
		return (-1);
	for (i = 0; i < sizeof(sound_amp) / sizeof(sound_amp[0]); i++) {
		a = &sound_amp[i];
		pair = a->numbered && sound_amp_ctl(fd, a, SOUND_AMP_MAX,
		    a->sw[0], &id) == 0;
		for (n = 1; n <= (a->numbered ? SOUND_AMP_MAX : 1); n++) {
			on = 0;
			for (k = 0; k < 2 && a->sw[k] != NULL; k++) {
				if (sound_amp_ctl(fd, a, n, a->sw[k], &id) != 0)
					continue;
				if (sound_switch(fd, &id, 1) != 0) {
					warn("monitor: sound: card %d's %s",
					    card, (const char *)id.name);
					rv = -1;
				} else
					on = 1;
			}
			if (!on)
				continue;
			warnx("monitor: sound: card %d's amp %s %d on", card,
			    a->part, n);
			/* A pair: the first the left, the second the right. */
			if (sound_amp_ctl(fd, a, n, SOUND_AMP_CHANNELS,
			    &id) == 0 && sound_item(fd, &id, !pair ? "L,R" :
			    n == 1 ? "L,L" : "R,R") != 0)
				warn("monitor: sound: card %d's %s", card,
				    (const char *)id.name);
		}
	}
	(void)close(fd);
	return (rv);
}

/*
 * The value of the volume control id (lo to hi) at db (0.01 dB), by its
 * dB table: a scale's or a min and max's.  hi when it has none, or db is
 * past its top: a codec's amp with no table is 0 dB at its top.
 */
static long
sound_at_db(int fd, const struct snd_ctl_elem_id *id, long lo, long hi,
    long db)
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
		if (step > 0 && min < db)
			v = lo + (db - min + step / 2) / step;
		break;
	case SNDRV_CTL_TLVT_DB_MINMAX:
	case SNDRV_CTL_TLVT_DB_MINMAX_MUTE:
		max = (int)t.w[3];
		if (max > min && min < db && max > db)
			v = lo + (hi - lo) * (db - min) / (max - min);
		break;
	}
	return (v < lo ? lo : v > hi ? hi : v);
}

/*
 * The volume control id at pct percent of db (0.01 dB) on every channel:
 * 0, or -1.
 */
static int
sound_volume_of_db(int fd, const struct snd_ctl_elem_id *id, long db, int pct)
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
	u = sound_at_db(fd, &info.id, info.value.integer.min,
	    info.value.integer.max, db);
	u = info.value.integer.min + (u - info.value.integer.min) * pct / 100;
	memset(&v, 0, sizeof(v));
	v.id = info.id;
	for (i = 0; i < info.count; i++)
		v.value.integer.value[i] = u;
	return (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v));
}

/*
 * The microphone's control ctl (its switch or its volume) on fd into *id:
 * the card's own, or a SoundWire codec's, then *m its microphone, else
 * NULL.  0, or -1 (ENOENT).
 */
static int
sound_mic_ctl(int fd, const char *ctl, struct snd_ctl_elem_id *id,
    const struct sound_mic **m)
{
	char	name[sizeof(id->name)];
	size_t	i;

	*m = NULL;
	if (sound_ctl(fd, ctl, id) == 0)
		return (0);
	for (i = 0; i < sizeof(sound_mic) / sizeof(sound_mic[0]); i++) {
		(void)snprintf(name, sizeof(name), "%s %s", sound_mic[i].name,
		    ctl);
		if (sound_ctl(fd, name, id) == 0) {
			*m = &sound_mic[i];
			return (0);
		}
	}
	return (-1);
}

/* m's codec on fd set to record from its microphones; a failure is said. */
static void
sound_mic_inputs(int fd, int card, const struct sound_mic *m)
{
	struct snd_ctl_elem_id	id;
	char			name[sizeof(id.name)];
	size_t			i;

	for (i = 0; i < SOUND_MIC_INPUTS && m->in[i].mux != NULL; i++) {
		(void)snprintf(name, sizeof(name), "%s %s", m->part,
		    m->in[i].mux);
		if (sound_ctl(fd, name, &id) != 0 ||
		    sound_item(fd, &id, m->in[i].item) != 0)
			warn("monitor: sound: card %d's %s", card, name);
	}
}

int
sound_capture(const char *devdir, int card, int on)
{
	const struct sound_mic	*m;
	struct snd_ctl_elem_id	 id;
	char			 p[PATH_MAX];
	int			 fd, rv;

	if (snprintf(p, sizeof(p), "%s/snd/controlC%d", devdir, card) >=
	    (int)sizeof(p) || (fd = open(p, O_RDWR | O_CLOEXEC |
	    O_NOFOLLOW)) < 0)
		return (-1);
	if ((rv = sound_mic_ctl(fd, SOUND_CAPTURE_SWITCH, &id, &m)) == 0) {
		if (on && m != NULL)
			sound_mic_inputs(fd, card, m);
		rv = sound_switch(fd, &id, on);
	}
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

/* The onboard sound as mon_sound_apply was last asked for it. */
static struct {
	int			on;
	char			addr[32];	/* "" none */
	int			card;		/* -1 none yet */
	struct keys_settings	s;
} asked = { .card = -1 };

/*
 * The function asked for's card, whole: its control node is the last its
 * driver makes.  N, or -1.
 */
static int
sound_card_whole(const char *sysroot, const char *devdir)
{
	char	p[PATH_MAX];
	int	card;

	if ((card = sound_card(sysroot, asked.addr)) < 0 || snprintf(p,
	    sizeof(p), "%s/snd/controlC%d", devdir, card) >= (int)sizeof(p) ||
	    access(p, F_OK) != 0)
		return (-1);
	return (card);
}

/* The levels asked for on card under devdir. */
static void
sound_levels(const char *devdir, int card)
{
	const struct keys_settings	*s = &asked.s;
	const struct sound_mic		*m;
	struct snd_ctl_elem_id		 id;
	char				 p[PATH_MAX];
	int				 fd, pct;

	if (snprintf(p, sizeof(p), "%s/snd/controlC%d", devdir, card) >=
	    (int)sizeof(p) || (fd = open(p, O_RDWR | O_CLOEXEC |
	    O_NOFOLLOW)) < 0) {
		warn("monitor: sound: card %d's control", card);
		return;
	}
	pct = (s->volume != 0 ? s->volume : KEYS_SET_VOLUME_DEFAULT) - 1;
	if (sound_master(fd, pct, s->mute == KEYS_SET_ON) != 0)
		warn("monitor: sound: card %d's master", card);
	else
		warnx("monitor: sound: card %d set", card);
	/*
	 * The microphone's level, of 0 dB, or of a SoundWire one's gain: a
	 * driver starts it at its floor.  A card with no capture has none
	 * to set.
	 */
	pct = (s->mic != 0 ? s->mic : KEYS_SET_MIC_DEFAULT) - 1;
	if (sound_mic_ctl(fd, SOUND_CAPTURE_VOLUME, &id, &m) == 0 &&
	    sound_volume_of_db(fd, &id, m != NULL ? SOUND_MIC_GAIN : 0,
	    pct) != 0)
		warn("monitor: sound: card %d's capture volume", card);
	(void)close(fd);
}

int
mon_sound_apply(const char *sysroot, const char *devdir, const char *addr,
    const struct keys_settings *s)
{
	struct timespec	ts = { 0, SOUND_CARD_STEP_MS * 1000000L };
	int		i, wait;

	asked.on = s->sound != KEYS_SET_OFF;
	asked.s = *s;
	asked.card = -1;
	if (addr == NULL || !asked.on) {
		asked.addr[0] = '\0';
		return (-1);
	}
	/* Just given its driver: its card a moment later. */
	wait = strcmp(asked.addr, addr) != 0 ?
	    SOUND_CARD_WAIT_MS / SOUND_CARD_STEP_MS : 0;
	(void)strlcpy(asked.addr, addr, sizeof(asked.addr));
	for (i = 0; (asked.card = sound_card_whole(sysroot, devdir)) < 0 &&
	    i < wait; i++)
		(void)nanosleep(&ts, NULL);
	if (asked.card < 0)
		warnx("monitor: sound: %s has no card", addr);
	else
		sound_levels(devdir, asked.card);
	return (asked.card);
}

int
mon_sound_late(const char *sysroot, const char *devdir)
{
	if (asked.addr[0] == '\0' || asked.card >= 0 ||
	    (asked.card = sound_card_whole(sysroot, devdir)) < 0)
		return (-1);
	warnx("monitor: sound: %s has its card %d now", asked.addr,
	    asked.card);
	sound_levels(devdir, asked.card);
	return (asked.card);
}

int
mon_sound_out(void)
{
	if (!asked.on)
		return (HELPER_SOUND_OUT_OFF);
	if (asked.addr[0] == '\0')
		return (HELPER_SOUND_OUT_NONE);
	return (asked.card < 0 ? HELPER_SOUND_OUT_DEAD :
	    HELPER_SOUND_OUT_READY);
}
