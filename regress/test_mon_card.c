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
 * test_mon_card -- the monitor's mixer and controls on a fake card: its
 * nodes plain files, the sound ioctls and poll answered here (the linker's
 * --wrap), the controls and the PCM's limits set by each check.
 *
 *   amps   a pair of rt1316: both on, the first left, the second right;
 *          one alone, both channels; a rt712's own; an unmuted card's
 *          controls never written
 *   mic    a rt713-dmic: its input, then its switch, on every channel;
 *          off again; its volume at 18 dB; an HD Audio card's own at 0 dB
 *   open   the mixer turns the amps on before it opens the PCM; a
 *          period of 10 ms where the card has it, its shortest where it
 *          has not; a rate it has not, refused
 *   out    the mixer's word on the output: ready, playing, refused, an
 *          amp that stays off, the card gone
 *   tone   the test tone: left, right, then silence to the close; one
 *          after a refusal opens the card again; no card, none
 *
 * It does not show that a real amp plays, or that a real microphone
 * hears.
 */

#include "lib/libcompat/strl.h"
#include "lib/libsession/helper.h"
#include "lib/libsession/mon_mix.h"
#include "lib/libsession/mon_sound.h"
#include "vmm/snd_wire.h"
#include "tally.h"

#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sound/asound.h>
#include <sound/tlv.h>

int	__real_ioctl(int, unsigned long, ...);
int	__wrap_ioctl(int, unsigned long, ...);
int	__real_poll(struct pollfd *, nfds_t, int);
int	__wrap_poll(struct pollfd *, nfds_t, int);

struct ctl {
	const char	*name;
	int		 count;		/* channels */
	const char	*item[4];	/* an enumeration's, else a switch */
	long		 v[4];
	int		 writes;
	long		 max;		/* a volume's top, else 0 */
	int		 at;		/* of all writes, its last one */
};

static pthread_mutex_t	mtx = PTHREAD_MUTEX_INITIALIZER;
static struct ctl	*ctls;
static size_t		 nctls;
static int		 writes;
static struct {
	unsigned int	period_min, rate;	/* the card's limits */
	unsigned int	period, buffer;		/* as set */
	int		opened;			/* HW_PARAMS taken */
	int		amps_first;		/* amps on before it */
	int		amps_dead;		/* no control is written */
	int		dead;			/* no period is taken */
	uint64_t	t0, frames;		/* since the first write */
	int		n;			/* periods written */
	int		peak[256][2];		/* each one's, left and right */
	int		closed;			/* n as it was dropped */
} pcm;

static char	dir[] = "/tmp/test_mon_card.XXXXXX";

static uint64_t
now_us(void)
{
	struct timespec	ts;

	(void)clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000);
}

static int
refuse(int e)
{
	errno = e;
	return (-1);
}

/* The control numid names, or NULL. */
static struct ctl *
ctl_of(const struct snd_ctl_elem_id *id)
{
	return (id->numid >= 1 && id->numid <= nctls ? &ctls[id->numid - 1] :
	    NULL);
}

static int
ctl_list(struct snd_ctl_elem_list *l)
{
	unsigned int	i;

	l->count = (unsigned int)nctls;
	for (i = 0, l->used = 0; l->offset + i < nctls && i < l->space; i++) {
		memset(&l->pids[i], 0, sizeof(l->pids[i]));
		l->pids[i].numid = l->offset + i + 1;
		l->pids[i].iface = SNDRV_CTL_ELEM_IFACE_MIXER;
		(void)strlcpy((char *)l->pids[i].name,
		    ctls[l->offset + i].name, sizeof(l->pids[i].name));
		l->used++;
	}
	return (0);
}

static int
ctl_info(struct snd_ctl_elem_info *f)
{
	struct ctl	*c = ctl_of(&f->id);
	unsigned int	 k = f->value.enumerated.item, n;

	if (c == NULL)
		return (refuse(ENOENT));
	f->count = (unsigned int)c->count;
	if (c->max != 0) {
		f->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
		f->value.integer.min = 0;
		f->value.integer.max = c->max;
		return (0);
	}
	if (c->item[0] == NULL) {
		f->type = SNDRV_CTL_ELEM_TYPE_BOOLEAN;
		return (0);
	}
	for (n = 0; n < 4 && c->item[n] != NULL; n++)
		;
	f->type = SNDRV_CTL_ELEM_TYPE_ENUMERATED;
	f->value.enumerated.items = n;
	/* As the kernel: past the last is the last. */
	(void)strlcpy(f->value.enumerated.name, c->item[k < n ? k : n - 1],
	    sizeof(f->value.enumerated.name));
	return (0);
}

static int
ctl_write(const struct snd_ctl_elem_value *v)
{
	struct ctl	*c = ctl_of(&v->id);
	int		 i;

	if (c == NULL)
		return (refuse(ENOENT));
	if (pcm.amps_dead)
		return (refuse(EIO));
	for (i = 0; i < c->count; i++)
		c->v[i] = c->item[0] != NULL ?
		    (long)v->value.enumerated.item[i] :
		    v->value.integer.value[i];
	c->writes++;
	c->at = ++writes;
	return (0);
}

/* A volume's scale: -17.25 dB at 0, 0.75 dB a step, as a rt713-dmic's. */
static int
ctl_tlv(struct snd_ctl_tlv *t)
{
	if (t->numid < 1 || t->numid > nctls || ctls[t->numid - 1].max == 0 ||
	    t->length < 4 * sizeof(t->tlv[0]))
		return (refuse(ENXIO));
	t->tlv[0] = SNDRV_CTL_TLVT_DB_SCALE;
	t->tlv[1] = 2 * sizeof(t->tlv[0]);
	t->tlv[2] = (unsigned int)-1725;
	t->tlv[3] = 75;
	return (0);
}

static struct snd_interval *
iv(struct snd_pcm_hw_params *p, int k)
{
	return (&p->intervals[k - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL]);
}

/* The card's limits against p; choose, its shortest period taken. */
static int
pcm_params(struct snd_pcm_hw_params *p, int choose)
{
	struct snd_interval	*r = iv(p, SNDRV_PCM_HW_PARAM_RATE);
	struct snd_interval	*s = iv(p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE);
	size_t			 i;

	if (r->min > pcm.rate || r->max < pcm.rate)
		return (refuse(EINVAL));
	if (s->max < pcm.period_min)
		return (refuse(EINVAL));
	if (s->min < pcm.period_min)
		s->min = pcm.period_min;
	if (!choose)
		return (0);
	s->max = s->min;
	pcm.period = s->min;
	pcm.buffer = s->min * iv(p, SNDRV_PCM_HW_PARAM_PERIODS)->min;
	pcm.frames = 0;
	pcm.amps_first = 1;
	for (i = 0; i < nctls; i++)
		if (strstr(ctls[i].name, "DAC Switch") != NULL &&
		    ctls[i].v[0] != 1)
			pcm.amps_first = 0;
	pcm.opened++;
	return (0);
}

/* Room for a period: the card plays at its rate, its buffer ahead. */
static int
pcm_room(void)
{
	return (pcm.frames == 0 || pcm.frames + SND_PERIOD_FRAMES <=
	    (now_us() - pcm.t0) * SND_RATE / 1000000 + pcm.buffer);
}

/* A write of the mix. */
static int
pcm_writei(struct snd_xferi *x)
{
	const int16_t	*s = x->buf;
	int		 k, *p;

	if (pcm.dead)
		return (refuse(ENODEV));
	if (!pcm_room())
		return (refuse(EAGAIN));
	if (pcm.frames == 0)
		pcm.t0 = now_us();
	pcm.frames += x->frames;
	for (k = 0; pcm.n < 256 && k < SND_PERIOD_FRAMES * 2; k++) {
		p = &pcm.peak[pcm.n][k % 2];
		if (abs(s[k]) > *p)
			*p = abs(s[k]);
	}
	pcm.n++;
	x->result = (snd_pcm_sframes_t)x->frames;
	return (0);
}

int
__wrap_ioctl(int fd, unsigned long req, ...)
{
	va_list	 ap;
	void	*arg;
	int	 rv;

	va_start(ap, req);
	arg = va_arg(ap, void *);
	va_end(ap);
	(void)pthread_mutex_lock(&mtx);
	switch (req) {
	case SNDRV_CTL_IOCTL_ELEM_LIST:
		rv = ctl_list(arg);
		break;
	case SNDRV_CTL_IOCTL_ELEM_INFO:
		rv = ctl_info(arg);
		break;
	case SNDRV_CTL_IOCTL_ELEM_WRITE:
		rv = ctl_write(arg);
		break;
	case SNDRV_CTL_IOCTL_TLV_READ:
		rv = ctl_tlv(arg);
		break;
	case SNDRV_CTL_IOCTL_PCM_NEXT_DEVICE:
		*(int *)arg = -1;	/* sound_pcm's device 0 */
		rv = 0;
		break;
	case SNDRV_PCM_IOCTL_HW_REFINE:
		rv = pcm_params(arg, 0);
		break;
	case SNDRV_PCM_IOCTL_HW_PARAMS:
		rv = pcm_params(arg, 1);
		break;
	case SNDRV_PCM_IOCTL_WRITEI_FRAMES:
		rv = pcm_writei(arg);
		break;
	case SNDRV_PCM_IOCTL_DROP:
		pcm.closed = pcm.n;
		rv = 0;
		break;
	case SNDRV_PCM_IOCTL_USER_PVERSION:
	case SNDRV_PCM_IOCTL_SW_PARAMS:
	case SNDRV_PCM_IOCTL_PREPARE:
		rv = 0;
		break;
	default:
		rv = __real_ioctl(fd, req, arg);
		break;
	}
	(void)pthread_mutex_unlock(&mtx);
	return (rv);
}

/*
 * The mixer's poll, the PCM the one fd it asks POLLOUT of: a file is always
 * ready, the card only with room, looked at each 2 ms.
 */
int
__wrap_poll(struct pollfd *pfd, nfds_t n, int ms)
{
	nfds_t	i, out = n;
	int	rv, room;

	for (i = 0; i < n; i++)
		if (pfd[i].events == POLLOUT)
			out = i;
	if (out == n)
		return (__real_poll(pfd, n, ms));
	for (;;) {
		(void)pthread_mutex_lock(&mtx);
		room = pcm.dead || pcm_room();
		(void)pthread_mutex_unlock(&mtx);
		pfd[out].events = room ? POLLOUT : 0;
		rv = __real_poll(pfd, n, 2);
		if (rv != 0 || (ms >= 0 && (ms -= 2) <= 0))
			return (rv);
	}
}

/* The fake card's controls and limits. */
static void
card(struct ctl *c, size_t n, unsigned int period_min, unsigned int rate)
{
	(void)pthread_mutex_lock(&mtx);
	ctls = c;
	nctls = n;
	memset(&pcm, 0, sizeof(pcm));
	pcm.period_min = period_min;
	pcm.rate = rate;
	(void)pthread_mutex_unlock(&mtx);
}

/* The PCM set up in ms: 1, or 0. */
static int
opened(int ms)
{
	int	i, n;

	for (i = 0; i < ms / 10; i++) {
		(void)pthread_mutex_lock(&mtx);
		n = pcm.opened;
		(void)pthread_mutex_unlock(&mtx);
		if (n > 0)
			return (1);
		(void)usleep(10000);
	}
	return (0);
}

/* mix_out() is want in ms: 1, or 0. */
static int
out_is(int want, int ms)
{
	int	i;

	for (i = 0; i < ms / 10; i++) {
		if (mix_out() == want)
			return (1);
		(void)usleep(10000);
	}
	return (0);
}

/*
 * The tone played whole in 3 s, the PCM closed: half a second at a tenth
 * of full scale on the left alone, then on the right, then a buffer of
 * silence at least.  1, or 0.
 */
static int
toned(void)
{
	int	i, n = 0, side, ok = 1;

	for (i = 0; i < 300 && n == 0; i++) {
		(void)usleep(10000);
		(void)pthread_mutex_lock(&mtx);
		n = pcm.closed;
		(void)pthread_mutex_unlock(&mtx);
	}
	if (n < 100 + (int)(pcm.buffer / SND_PERIOD_FRAMES) || n > 256)
		return (0);
	for (i = 0; i < n; i++) {
		side = i / 50;
		if (side > 1)
			ok = ok && pcm.peak[i][0] == 0 && pcm.peak[i][1] == 0;
		else
			ok = ok && pcm.peak[i][side] > 3000 &&
			    pcm.peak[i][side] < 3300 &&
			    pcm.peak[i][!side] == 0;
	}
	return (ok);
}

/* dir/snd/name, an empty file, or gone: 0, or -1. */
static int
node(const char *name, int make)
{
	char	p[128];
	int	fd;

	(void)snprintf(p, sizeof(p), "%s/snd/%s", dir, name);
	if (!make)
		return (unlink(p));
	if ((fd = open(p, O_WRONLY | O_CREAT | O_CLOEXEC, 0600)) < 0)
		return (-1);
	return (close(fd));
}

/* Every channel of c is v: 1, or 0. */
static int
all(const struct ctl *c, long v)
{
	int	i;

	for (i = 0; i < c->count; i++)
		if (c->v[i] != v)
			return (0);
	return (c->writes > 0);
}

/* The card's volumes as the settings say, by a sysfs of its own. */
static int
applied(void)
{
	struct keys_settings	s;
	char			cmd[512], sys[64];
	int			card;

	(void)snprintf(sys, sizeof(sys), "%s/sys", dir);
	(void)snprintf(cmd, sizeof(cmd), "cd %s && d=sys/bus/pci/devices/"
	    "0000:00:1f.3/sof_sdw/sound/card0 && mkdir -p $d sys/class/sound "
	    "&& ln -s ../../../$d sys/class/sound/card0", dir);
	if (system(cmd) != 0)
		errx(1, "%s", cmd);
	memset(&s, 0, sizeof(s));
	card = mon_sound_apply(sys, dir, "0000:00:1f.3", &s);
	(void)snprintf(cmd, sizeof(cmd), "rm -r %s", sys);
	if (system(cmd) != 0)
		errx(1, "%s", cmd);
	return (card);
}

#define MIX_LONG	(SND_WINDOW * SND_PERIOD_FRAMES)	/* a period */
#define N(a)	(sizeof(a) / sizeof((a)[0]))
#define SELECT	{ "L,R", "L,L", "R,R", NULL }

int
main(void)
{
	struct ctl	two[] = {
		{ .name = "Speaker Switch", .count = 1 },
		{ .name = "rt1316-1 RX Channel Select", .count = 1,
		    .item = SELECT },
		{ .name = "rt1316-1 DAC Switch", .count = 2 },
		{ .name = "rt1316-2 RX Channel Select", .count = 1,
		    .item = SELECT },
		{ .name = "rt1316-2 DAC Switch", .count = 2 },
	};
	struct ctl	one[] = {
		{ .name = "rt1316-1 RX Channel Select", .count = 1,
		    .item = SELECT, .v = { 2, 0 } },
		{ .name = "rt1316-1 DAC Switch", .count = 2 },
	};
	struct ctl	codec[] = {
		{ .name = "rt712 OT23 L Switch", .count = 1 },
		{ .name = "rt712 OT23 R Switch", .count = 1 },
	};
	struct ctl	hda[] = {
		{ .name = "Master Playback Switch", .count = 1 },
		{ .name = "Speaker Playback Switch", .count = 2 },
	};
	struct ctl	mic[] = {
		{ .name = "rt713 FU0F Capture Switch", .count = 2 },
		{ .name = "rt713-dmic FU1E Capture Switch", .count = 4 },
		{ .name = "rt713-dmic FU1E Capture Volume", .count = 4,
		    .max = 63 },
		{ .name = "rt713-dmic ADC 25 Mux", .count = 1,
		    .item = { "DMIC2", "DMIC1", NULL } },
	};
	struct ctl	hdamic[] = {
		{ .name = "Capture Switch", .count = 2 },
		{ .name = "Capture Volume", .count = 2, .max = 63 },
	};
	static struct snd_play	loud;
	char		p[64];
	int		sv[2], ok;

	tally_plan(21);
	printf("--- test_mon_card ---\n");
	if (mkdtemp(dir) == NULL)
		err(1, "mkdtemp");
	(void)snprintf(p, sizeof(p), "%s/snd", dir);
	if (mkdir(p, 0700) != 0 || node("controlC0", 1) != 0 ||
	    node("pcmC0D0p", 1) != 0)
		err(1, "%s", p);

	card(two, N(two), SND_PERIOD_FRAMES, SND_RATE);
	tally_check(sound_amps(dir, 0) == 0 && two[2].v[0] == 1 &&
	    two[2].v[1] == 1 && two[4].v[0] == 1 && two[4].v[1] == 1,
	    "a pair of amps: both on, each channel");
	tally_check(two[1].v[0] == 1 && two[3].v[0] == 2 &&
	    two[0].writes == 0,
	    "the first the left, the second the right; the speaker's mute "
	    "not touched");
	card(one, N(one), SND_PERIOD_FRAMES, SND_RATE);
	tally_check(sound_amps(dir, 0) == 0 && one[1].v[0] == 1 &&
	    one[0].v[0] == 0, "an amp alone: on, both channels");
	card(codec, N(codec), SND_PERIOD_FRAMES, SND_RATE);
	tally_check(sound_amps(dir, 0) == 0 && codec[0].v[0] == 1 &&
	    codec[1].v[0] == 1, "a codec's own amp: both sides on");
	card(hda, N(hda), SND_PERIOD_FRAMES, SND_RATE);
	tally_check(sound_amps(dir, 0) == 0 && hda[0].writes == 0 &&
	    hda[1].writes == 0, "a card with no such amp: not written");

	card(mic, N(mic), SND_PERIOD_FRAMES, SND_RATE);
	tally_check(sound_capture(dir, 0, 1) == 0 && all(&mic[1], 1),
	    "a SoundWire microphone: on, every channel");
	tally_check(all(&mic[3], 1) && mic[3].at < mic[1].at &&
	    mic[0].writes == 0, "its input its microphone, before it is on; "
	    "the headset's not touched");
	tally_check(sound_capture(dir, 0, 0) == 0 && all(&mic[1], 0),
	    "a SoundWire microphone: off again");
	tally_check(applied() == 0 && all(&mic[2], 47),
	    "its volume: 18 dB when not set");
	card(hdamic, N(hdamic), SND_PERIOD_FRAMES, SND_RATE);
	tally_check(sound_capture(dir, 0, 1) == 0 && all(&hdamic[0], 1),
	    "an HD Audio card's microphone: its own switch");
	tally_check(applied() == 0 && all(&hdamic[1], 23),
	    "an HD Audio card's microphone: 0 dB when not set");

	if (mix_start(dir) != 0)
		errx(1, "no mixer");
	two[2].v[0] = two[4].v[0] = 0;
	card(two, N(two), SND_PERIOD_FRAMES, SND_RATE);
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0)
		err(1, "socketpair");
	mix_card(0);
	ok = mix_out() == HELPER_SOUND_OUT_READY;
	(void)mix_add(1, sv[0]);
	tally_check(opened(2000) && pcm.period == SND_PERIOD_FRAMES &&
	    pcm.amps_first, "the mixer: the amps on, then the PCM at 10 ms");
	(void)usleep(50000);
	tally_check(ok && mix_out() == HELPER_SOUND_OUT_READY,
	    "output: ready, with no session and with a silent one");
	loud.op = SND_PLAY;
	loud.frames = SND_PERIOD_FRAMES;
	memset(loud.pcm, 1, sizeof(loud.pcm));
	(void)send(sv[1], &loud, sizeof(loud), MSG_NOSIGNAL);
	ok = out_is(HELPER_SOUND_OUT_PLAYING, 1000);
	tally_check(ok && out_is(HELPER_SOUND_OUT_READY, 2000),
	    "output: playing as a session sounds, then ready");

	mix_card(-1);
	card(two, N(two), 1024, SND_RATE);
	mix_card(0);
	tally_check(opened(2000) && pcm.period == 1024 &&
	    pcm.buffer == 4 * 1024, "a card with no 10 ms period: its "
	    "shortest");

	mix_card(-1);
	card(two, N(two), SND_PERIOD_FRAMES, 44100);
	mix_card(0);
	tally_check(out_is(HELPER_SOUND_OUT_REFUSED, 2000) && !opened(100),
	    "a card with no 48000 Hz: refused, and said");

	mix_card(-1);
	card(two, N(two), SND_PERIOD_FRAMES, SND_RATE);
	pcm.amps_dead = 1;
	mix_card(0);
	tally_check(out_is(HELPER_SOUND_OUT_AMP, 2000) && opened(100),
	    "an amp that stays off: said, the card open");

	mix_card(-1);
	card(two, N(two), SND_PERIOD_FRAMES, SND_RATE);
	pcm.dead = 1;
	mix_card(0);
	tally_check(out_is(HELPER_SOUND_OUT_GONE, 2000),
	    "a card that fails as it plays: gone");
	ok = mix_tone() != 0;

	/* No session from here: the tone alone opens the card. */
	mix_end(1);
	mix_card(-1);
	card(two, N(two), SND_PERIOD_FRAMES, SND_RATE);
	mix_card(0);
	ok = ok && mix_tone() == 0;
	tally_check(ok && toned(), "tone: none on a card gone; left, right, "
	    "silence, the card closed");

	card(two, N(two), MIX_LONG, SND_RATE);
	tally_check(mix_tone() == 0 && toned(), "tone: whole on a card with "
	    "the longest buffer too");

	card(two, N(two), SND_PERIOD_FRAMES, 44100);
	(void)mix_tone();
	ok = out_is(HELPER_SOUND_OUT_REFUSED, 2000);
	card(two, N(two), SND_PERIOD_FRAMES, SND_RATE);
	tally_check(ok && mix_tone() == 0 && toned() &&
	    out_is(HELPER_SOUND_OUT_READY, 2000),
	    "tone: tries a refused card again");

	(void)close(sv[1]);
	(void)node("controlC0", 0);
	(void)node("pcmC0D0p", 0);
	(void)rmdir(p);
	(void)rmdir(dir);
	return (tally_done());
}
