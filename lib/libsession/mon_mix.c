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
 * mon_mix.c -- the monitor's mixer (mon_mix.h).
 */

#define _GNU_SOURCE	/* pipe2 */

#include "lib/libsession/helper.h"	/* HELPER_SOUND_OUT_* */
#include "lib/libsession/mix_ring.h"
#include "lib/libsession/mon_mix.h"
#include "lib/libsession/mon_sound.h"
#include "vmm/snd_wire.h"

#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sound/asound.h>

/*
 * The PCM's buffer, in the card's periods.  A card's period is the
 * mixer's, 10 ms, so its buffer 40 ms; a card that takes none so short
 * (a DSP's burst is its floor) gets its shortest, up to the periods a VM
 * holds, all a card can take of one at a time.
 */
#define MIX_PERIODS	4
#define MIX_PERIOD_MAX	(SND_WINDOW * SND_PERIOD_FRAMES)
/* The mix sounds this long past its last sample not zero: 1 s. */
#define MIX_SOUNDS_NS	1000000000ULL
/*
 * The test tone, in periods: the left channel, the right, then silence as
 * long as the longest buffer, so the PCM's close cuts no tone.
 */
#define MIX_TONE_SIDE	50
#define MIX_TONE	(2 * MIX_TONE_SIDE + MIX_PERIODS * SND_WINDOW)

struct mix_src {
	int		fd;		/* -1: no source */
	int		wfd;		/* a stream's FIFO's own write end */
	int		mfd;		/* a stream's microphone FIFO, or -1 */
	int		stream;		/* raw bytes, no credits: a container's */
	int		on;
	uint32_t	first, n;	/* a VM's periods held, a ring */
	uint64_t	later;		/* a stream is not read before this */
	int		deaf;		/* its last microphone period refused */
	uint64_t	said, deaf_said;	/* 0: not yet */
};

/*
 * Each slot's samples, apart from mx: the zeroed BSS, never cleared, so
 * a slot's pages are made only once a source uses it.
 */
static union {
	int16_t		q[SND_WINDOW][SND_PERIOD_FRAMES * SND_CHANNELS]; /* VM */
	struct mix_ring	ring;					 /* stream */
} buf[MIX_SRC_MAX];

static struct {
	pthread_mutex_t	 mtx;
	pthread_t	 th;
	int		 wake[2];	/* a change -> the thread */
	const char	*devdir;
	int		 card;
	int		 pcm;		/* -1 closed */
	int		 refused;	/* the open's failure said */
	int		 gone;		/* it failed as it played */
	int		 amp;		/* an amp stayed off */
	uint64_t	 sounded;	/* the last period not of silence */
	int		 tone;		/* the test tone's periods to go */
	int		 mic;		/* the slot it records for, or -1 */
	int		 cap;		/* the capture PCM, -1 closed */
	int		 cap_refused;	/* its open's failure said */
	uint64_t	 tick;		/* the next dropped period */
	struct mix_src	 src[MIX_SRC_MAX];
	struct snd_play	 rec;
	struct snd_play	 heard;		/* a period of the capture, SND_REC */
	int16_t		 out[SND_PERIOD_FRAMES * SND_CHANNELS];
	uint8_t		 spill[SND_PERIOD_BYTES];	/* a full ring's read */
} mx;

static uint64_t
now_ns(void)
{
	struct timespec	ts;

	(void)clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec);
}

static void	src_end(int);
static void	cap_close(void);

static int
src_add(int slot, int fd, int wfd, int mfd)
{
	struct mix_src	*s;

	if (slot < 0 || slot >= MIX_SRC_MAX || mx.src[slot].fd >= 0)
		return (-1);
	s = &mx.src[slot];
	s->fd = fd;
	s->wfd = wfd;
	s->mfd = mfd;
	s->stream = wfd >= 0;
	s->on = 1;
	s->first = s->n = 0;
	s->later = s->said = s->deaf_said = 0;
	s->deaf = 0;
	if (s->stream)
		mix_ring_reset(&buf[slot].ring);
	return (0);
}

static void
src_end(int slot)
{
	if (slot < 0 || slot >= MIX_SRC_MAX || mx.src[slot].fd < 0)
		return;
	(void)close(mx.src[slot].fd);
	if (mx.src[slot].wfd >= 0)
		(void)close(mx.src[slot].wfd);
	if (mx.src[slot].mfd >= 0)
		(void)close(mx.src[slot].mfd);
	mx.src[slot].fd = mx.src[slot].wfd = mx.src[slot].mfd = -1;
	mx.src[slot].n = 0;
	/* The microphone goes off with its session: never another's. */
	if (mx.mic == slot) {
		mx.mic = -1;
		cap_close();
	}
}

static void
src_set(int slot, int on)
{
	if (slot >= 0 && slot < MIX_SRC_MAX && mx.src[slot].fd >= 0)
		mx.src[slot].on = on != 0;
}

static int
src_get(int slot)
{
	if (slot < 0 || slot >= MIX_SRC_MAX || mx.src[slot].fd < 0)
		return (-1);
	return (mx.src[slot].on);
}

static void
pcm_close(void)
{
	if (mx.pcm < 0)
		return;
	(void)ioctl(mx.pcm, SNDRV_PCM_IOCTL_DROP);
	(void)close(mx.pcm);
	mx.pcm = -1;
	mx.tick = now_ns();
}

static void
cap_close(void)
{
	if (mx.cap < 0)
		return;
	(void)ioctl(mx.cap, SNDRV_PCM_IOCTL_DROP);
	(void)close(mx.cap);
	mx.cap = -1;
	(void)sound_capture(mx.devdir, mx.card, 0);
	warnx("monitor: sound: card %d not recording", mx.card);
}

static void
card_set(int card)
{
	if (card == mx.card)
		return;
	pcm_close();
	cap_close();
	mx.card = card;
	mx.refused = mx.cap_refused = mx.gone = mx.amp = 0;
	mx.tone = 0;
}

/* The mask m holds bit alone. */
static void
mask_one(struct snd_mask *m, unsigned int bit)
{
	memset(m, 0, sizeof(*m));
	m->bits[bit / 32] = 1U << (bit % 32);
}

/* The interval i is v alone. */
static void
interval_one(struct snd_interval *i, unsigned int v)
{
	memset(i, 0, sizeof(*i));
	i->min = i->max = v;
	i->integer = 1;
}

#define HWM(p, k)	(&(p)->masks[(k) - SNDRV_PCM_HW_PARAM_FIRST_MASK])
#define HWI(p, k)	(&(p)->intervals[(k) - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL])

/* What the mixer asks of a card, in the order hw_ask sets it. */
static const char *const	hw_asks[] = {
	"interleaved access", "S16_LE", "2 channels", "48000 Hz",
	"a period of 10 to 40 ms", "4 periods"
};
#define HW_ASKS	((int)(sizeof(hw_asks) / sizeof(hw_asks[0])))

/* hw any the card has, but for the first n of hw_asks. */
static void
hw_ask(struct snd_pcm_hw_params *hw, int n)
{
	int	k;

	memset(hw, 0, sizeof(*hw));
	for (k = SNDRV_PCM_HW_PARAM_FIRST_MASK;
	    k <= SNDRV_PCM_HW_PARAM_LAST_MASK; k++)
		memset(HWM(hw, k), 0xff, sizeof(struct snd_mask));
	for (k = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL;
	    k <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; k++)
		HWI(hw, k)->max = UINT_MAX;
	hw->rmask = ~0U;
	if (n > 0)
		mask_one(HWM(hw, SNDRV_PCM_HW_PARAM_ACCESS),
		    SNDRV_PCM_ACCESS_RW_INTERLEAVED);
	if (n > 1) {
		mask_one(HWM(hw, SNDRV_PCM_HW_PARAM_FORMAT),
		    SNDRV_PCM_FORMAT_S16_LE);
		mask_one(HWM(hw, SNDRV_PCM_HW_PARAM_SUBFORMAT),
		    SNDRV_PCM_SUBFORMAT_STD);
	}
	if (n > 2)
		interval_one(HWI(hw, SNDRV_PCM_HW_PARAM_CHANNELS),
		    SND_CHANNELS);
	if (n > 3)
		interval_one(HWI(hw, SNDRV_PCM_HW_PARAM_RATE), SND_RATE);
	if (n > 4) {
		interval_one(HWI(hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE),
		    SND_PERIOD_FRAMES);
		HWI(hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE)->max = MIX_PERIOD_MAX;
	}
	if (n > 5)
		interval_one(HWI(hw, SNDRV_PCM_HW_PARAM_PERIODS), MIX_PERIODS);
}

/* The card on fd refused hw_asks whole: the first it has not, said. */
static void
hw_refused(int fd)
{
	struct snd_pcm_hw_params	hw;
	int				n;

	for (n = 1; n <= HW_ASKS; n++) {
		hw_ask(&hw, n);
		if (ioctl(fd, SNDRV_PCM_IOCTL_HW_REFINE, &hw) != 0) {
			warnx("monitor: sound: card %d has no %s", mx.card,
			    hw_asks[n - 1]);
			return;
		}
	}
}

/*
 * The card's PCM, playback (dir 'p') or capture ('c'), open, set to the
 * one format, its period and buffer (MIX_PERIODS; the kernel picks the
 * shortest period asked for), and prepared: its fd, or -1.
 */
static int
pcm_setup(char dir)
{
	struct snd_pcm_hw_params	hw;
	struct snd_pcm_sw_params	sw;
	char				p[PATH_MAX];
	unsigned int			period;
	int				v = SNDRV_PCM_VERSION, k, fd = -1;

	if (snprintf(p, sizeof(p), "%s/snd/pcmC%dD%d%c", mx.devdir, mx.card,
	    sound_pcm(mx.devdir, mx.card, dir), dir) >= (int)sizeof(p) ||
	    (fd = open(p, O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW)) < 0 ||
	    ioctl(fd, SNDRV_PCM_IOCTL_USER_PVERSION, &v) != 0)
		goto bad;
	hw_ask(&hw, HW_ASKS);
	if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) != 0) {
		k = errno;
		if (dir == 'c' ? !mx.cap_refused : !mx.refused)
			hw_refused(fd);
		errno = k;
		goto bad;
	}
	period = HWI(&hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE)->min;
	if (period != SND_PERIOD_FRAMES)
		warnx("monitor: sound: card %d's period is %u frames", mx.card,
		    period);
	memset(&sw, 0, sizeof(sw));
	sw.avail_min = SND_PERIOD_FRAMES;
	sw.start_threshold = dir == 'c' ? 1 : 2 * period;
	sw.stop_threshold = MIX_PERIODS * period;
	sw.period_step = 1;
	sw.proto = SNDRV_PCM_VERSION;
	if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) != 0 ||
	    ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) != 0 ||
	    (dir == 'c' && ioctl(fd, SNDRV_PCM_IOCTL_START) != 0))
		goto bad;
	return (fd);
bad:
	k = errno;
	if (fd >= 0)
		(void)close(fd);
	errno = k;
	return (-1);
}

/*
 * The speaker's amps on, the playback PCM open and prepared: 0, or -1
 * (said once a card).  An amp that stays off is said, and the PCM opens:
 * a pair can have one that plays.
 */
static int
pcm_open(void)
{
	mx.amp = sound_amps(mx.devdir, mx.card) != 0;
	if ((mx.pcm = pcm_setup('p')) >= 0) {
		warnx("monitor: sound: card %d playing", mx.card);
		return (0);
	}
	if (!mx.refused)
		warn("monitor: sound: card %d's PCM", mx.card);
	mx.refused = 1;
	mx.tone = 0;
	return (-1);
}

/* The capture PCM open and started: 0, or -1 (said once a card). */
static int
cap_open(void)
{
	/* The codec's capture on: a driver starts it off (no sound in). */
	if (sound_capture(mx.devdir, mx.card, 1) != 0)
		warn("monitor: sound: card %d's capture switch", mx.card);
	if ((mx.cap = pcm_setup('c')) >= 0) {
		warnx("monitor: sound: card %d recording", mx.card);
		return (0);
	}
	if (!mx.cap_refused)
		warn("monitor: sound: card %d's capture", mx.card);
	mx.cap_refused = 1;
	(void)sound_capture(mx.devdir, mx.card, 0);
	return (-1);
}

/*
 * The microphone's period for slot written, or not (ok 0, errno why):
 * the first one not after one that was, said.
 */
static void
heard_by(int slot, int ok)
{
	struct mix_src	*s = &mx.src[slot];
	uint64_t	 t = now_ns();

	if (!ok && !s->deaf && (s->deaf_said == 0 ||
	    t - s->deaf_said >= MIX_SAY_NS)) {
		warn("monitor: sound: slot %d does not take its microphone",
		    slot);
		s->deaf_said = t;
	}
	s->deaf = !ok;
}

/*
 * One period of the capture to the microphone's session, as it came:
 * a VM's as an SND_REC record, a container's raw into its microphone
 * FIFO.  A peer with no room loses the period, said; a VM gone ends it.  An
 * overrun is PREPARE, START and on; a card gone closes the capture.
 */
static void
hear(void)
{
	struct snd_xferi	 x;
	struct mix_src		*s;

	memset(&x, 0, sizeof(x));
	x.buf = mx.heard.pcm;
	x.frames = SND_PERIOD_FRAMES;
	if (ioctl(mx.cap, SNDRV_PCM_IOCTL_READI_FRAMES, &x) != 0) {
		if (errno == EAGAIN)
			return;
		if (errno == EPIPE && ioctl(mx.cap,
		    SNDRV_PCM_IOCTL_PREPARE) == 0 && ioctl(mx.cap,
		    SNDRV_PCM_IOCTL_START) == 0)
			return;
		warn("monitor: sound: card %d's capture gone", mx.card);
		cap_close();
		mx.cap_refused = 1;
		return;
	}
	if (x.result != SND_PERIOD_FRAMES || mx.mic < 0)
		return;
	s = &mx.src[mx.mic];
	if (s->stream) {
		/* A period is under PIPE_BUF: it goes whole, or not at all. */
		if (s->mfd >= 0)
			heard_by(mx.mic, write(s->mfd, mx.heard.pcm,
			    SND_PERIOD_BYTES) == SND_PERIOD_BYTES);
		return;
	}
	if (send(s->fd, &mx.heard, sizeof(mx.heard), MSG_DONTWAIT |
	    MSG_NOSIGNAL) >= 0)
		heard_by(mx.mic, 1);
	else if (errno == EAGAIN || errno == ENOBUFS)
		heard_by(mx.mic, 0);
	else
		src_end(mx.mic);
}

/* 1 when slot's samples go to the card: on, and a card that plays. */
static int
plays(int slot)
{
	return (mx.src[slot].on && mx.card >= 0 && !mx.refused);
}

/* A VM's oldest period taken, a credit back.  A peer gone ends it. */
static void
take(int slot)
{
	struct mix_src		*s = &mx.src[slot];
	struct snd_credit	 c;

	s->first = (s->first + 1) % SND_WINDOW;
	s->n--;
	c.op = SND_CREDIT;
	c.n = 1;
	if (send(s->fd, &c, sizeof(c), MSG_DONTWAIT | MSG_NOSIGNAL) !=
	    (ssize_t)sizeof(c))
		src_end(slot);
}

/*
 * A stream's bytes, as they came, into its ring (mix_ring: its writer's
 * clock and the card's drift apart), or nowhere while it does not play.
 * With more there after MIX_READS, the rest a period later: the card
 * takes a period in that time, and the lock is held for no more.
 */
static void
read_stream(int slot)
{
	struct mix_ring	*g = &buf[slot].ring;
	uint8_t		*at;
	size_t		 room;
	ssize_t		 r;
	int		 i, on = plays(slot);

	for (i = 0; i < MIX_READS; i++) {
		if (on && (room = mix_ring_room(g, &at)) > 0) {
			if ((r = read(mx.src[slot].fd, at, room)) <= 0)
				return;	/* EAGAIN, or no writer: ours stays */
			mix_ring_put(g, (size_t)r);
			continue;
		}
		if ((r = read(mx.src[slot].fd, mx.spill,
		    sizeof(mx.spill))) <= 0)
			return;
		if (!on)
			continue;
		/* Full: the oldest period goes only for new bytes. */
		mix_ring_drop(g);
		mix_ring_fill(g, mx.spill, (size_t)r);
	}
	mx.src[slot].later = now_ns() + SND_PERIOD_NS;
}

/* One record from slot's socket: a period held, or the source ended. */
static void
recv_one(int slot)
{
	struct mix_src	*s = &mx.src[slot];
	ssize_t		 r;

	if (s->stream) {
		read_stream(slot);
		return;
	}
	r = recv(s->fd, &mx.rec, sizeof(mx.rec), MSG_DONTWAIT);
	if (r < 0 && (errno == EAGAIN || errno == EINTR))
		return;
	if (r != (ssize_t)sizeof(mx.rec) || mx.rec.op != SND_PLAY ||
	    mx.rec.frames != SND_PERIOD_FRAMES || s->n == SND_WINDOW) {
		if (r > 0)
			warnx("monitor: sound: slot %d broke its protocol",
			    slot);
		src_end(slot);
		return;
	}
	memcpy(buf[slot].q[(s->first + s->n) % SND_WINDOW], mx.rec.pcm,
	    sizeof(buf[slot].q[0]));
	s->n++;
}

/* 1 when a VM the clock takes from has a period: yanked, or no card. */
static int
have_dropped(void)
{
	int	i;

	for (i = 0; i < MIX_SRC_MAX; i++)
		if (mx.src[i].fd >= 0 && mx.src[i].n > 0 && !plays(i))
			return (1);
	return (0);
}

/*
 * The card's period of slot into one, taken: a stream's as its ring
 * gives it (mix_ring: a frame slipped for its clock's drift).  0, or -1
 * when it has none due.
 */
static int
next_period(int slot, int16_t *one)
{
	if (mx.src[slot].stream) {
		if (!mix_ring_due(&buf[slot].ring, now_ns()))
			return (-1);
		mix_ring_period(&buf[slot].ring, one);
		return (0);
	}
	if (mx.src[slot].n == 0)
		return (-1);
	memcpy(one, buf[slot].q[mx.src[slot].first], sizeof(buf[slot].q[0]));
	take(slot);
	return (0);
}

/*
 * Period n of the test tone added to sum: 1 kHz at a tenth of full scale,
 * the left channel's periods then the right's, each side faded in and out
 * over a period, no click; past both, nothing.
 */
static void
tone_add(int32_t *sum, int n)
{
	/* A quarter of the sine, 48 frames a cycle. */
	static const int16_t	quarter[13] = {
		0, 428, 848, 1254, 1638, 1995, 2317, 2600, 2838, 3028, 3165,
		3249, 3277
	};
	int			k, i, v, side = n / MIX_TONE_SIDE;

	if (side > 1)
		return;
	n %= MIX_TONE_SIDE;
	for (k = 0; k < SND_PERIOD_FRAMES; k++) {
		i = k % 24;
		v = quarter[i > 12 ? 24 - i : i];
		if (k % 48 >= 24)
			v = -v;
		if (n == 0)
			v = v * k / SND_PERIOD_FRAMES;
		else if (n == MIX_TONE_SIDE - 1)
			v = v * (SND_PERIOD_FRAMES - k) / SND_PERIOD_FRAMES;
		sum[k * SND_CHANNELS + side] += v;
	}
}

/*
 * One period of every source on that has one, and of the test tone,
 * summed and clipped into mx.out, each taken; silence when none has.
 */
static void
mix_one(void)
{
	int32_t	sum[SND_PERIOD_FRAMES * SND_CHANNELS];
	int16_t	one[SND_PERIOD_FRAMES * SND_CHANNELS];
	size_t	k;
	int	i, sounds = 0;

	memset(sum, 0, sizeof(sum));
	for (i = 0; i < MIX_SRC_MAX; i++) {
		if (mx.src[i].fd < 0 || !mx.src[i].on ||
		    next_period(i, one) != 0)
			continue;
		for (k = 0; k < SND_PERIOD_FRAMES * SND_CHANNELS; k++)
			sum[k] += one[k];
	}
	if (mx.tone > 0)
		tone_add(sum, MIX_TONE - mx.tone--);
	for (k = 0; k < SND_PERIOD_FRAMES * SND_CHANNELS; k++) {
		mx.out[k] = (int16_t)(sum[k] > INT16_MAX ? INT16_MAX :
		    sum[k] < INT16_MIN ? INT16_MIN : sum[k]);
		sounds |= mx.out[k] != 0;
	}
	if (sounds)
		mx.sounded = now_ns();
}

/*
 * mx.out to the PCM: 1 written, 0 no room, -1 the card gone.  An
 * underrun is PREPARE and once more.
 */
static int
pcm_write(void)
{
	struct snd_xferi	x;
	int			try;

	for (try = 0; try < 2; try++) {
		memset(&x, 0, sizeof(x));
		x.buf = mx.out;
		x.frames = SND_PERIOD_FRAMES;
		if (ioctl(mx.pcm, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) == 0)
			return (1);
		if (errno == EAGAIN)
			return (0);
		if (errno != EPIPE || ioctl(mx.pcm,
		    SNDRV_PCM_IOCTL_PREPARE) != 0)
			break;
	}
	warn("monitor: sound: card %d gone", mx.card);
	return (-1);
}

/* 1 when the mixer holds a source, on or yanked, or the test tone. */
static int
have_src(void)
{
	int	i;

	if (mx.tone > 0)
		return (1);
	for (i = 0; i < MIX_SRC_MAX; i++)
		if (mx.src[i].fd >= 0)
			return (1);
	return (0);
}

/*
 * The PCM has room for a period (poll's POLLOUT is avail_min, one
 * period): one mixed, or silence while the sources pause; closed once
 * the last source is gone.  A period is taken only with room for it.
 */
static void
play(void)
{
	if (!have_src()) {
		pcm_close();
		return;
	}
	mix_one();
	if (pcm_write() < 0) {
		pcm_close();
		mx.card = -1;
		mx.gone = 1;
		mx.tone = 0;
	}
}

/*
 * Every stream's: one that does not play holds nothing, or it would be
 * heard as it plays again; what one that plays has lost, said.
 */
static void
streams(uint64_t t)
{
	struct mix_ring	*g;
	struct mix_src	*s;
	int		 i;

	for (i = 0; i < MIX_SRC_MAX; i++) {
		s = &mx.src[i];
		if (s->fd < 0 || !s->stream)
			continue;
		g = &buf[i].ring;
		if (!plays(i))
			mix_ring_reset(g);
		if ((g->lost == 0 && g->gaps == 0) || (s->said != 0 &&
		    t - s->said < MIX_SAY_NS))
			continue;
		warnx("monitor: sound: slot %d: %u periods lost, %u gaps", i,
		    g->lost, g->gaps);
		g->lost = g->gaps = 0;
		s->said = t;
	}
}

/* The clock's periods: one of each dropped VM's, each tick due. */
static void
drop(uint64_t t)
{
	int	i;

	if (!have_dropped()) {
		mx.tick = t;
		return;
	}
	/* Late by more than a period (the first, a stall): from now. */
	if (mx.tick + SND_PERIOD_NS < t)
		mx.tick = t;
	while (mx.tick <= t) {
		for (i = 0; i < MIX_SRC_MAX; i++)
			if (mx.src[i].fd >= 0 && mx.src[i].n > 0 && !plays(i))
				take(i);
		mx.tick += SND_PERIOD_NS;
	}
}

/* *ms at most the time from t until at, a timeout for poll. */
static void
sooner(int *ms, uint64_t at, uint64_t t)
{
	int	d = at > t ? (int)((at - t) / 1000000) + 1 : 0;

	if (*ms < 0 || d < *ms)
		*ms = d;
}

/*
 * The descriptors to poll into pfd, at most max: their count.  *ms the
 * timeout the mixer wants, -1 none.
 */
static int
fds(struct pollfd *pfd, int max, int *ms)
{
	uint64_t	t = now_ns();
	int		i, n = 0;

	*ms = -1;
	for (i = 0; i < MIX_SRC_MAX && n < max; i++) {
		if (mx.src[i].fd < 0)
			continue;
		if (mx.src[i].later > t) {
			sooner(ms, mx.src[i].later, t);
			continue;
		}
		pfd[n].fd = mx.src[i].fd;
		pfd[n].events = POLLIN;
		pfd[n++].revents = 0;
	}
	if (mx.pcm >= 0 && n < max) {
		pfd[n].fd = mx.pcm;
		pfd[n].events = POLLOUT;
		pfd[n++].revents = 0;
	}
	if (mx.cap >= 0 && n < max) {
		pfd[n].fd = mx.cap;
		pfd[n].events = POLLIN;
		pfd[n++].revents = 0;
	}
	if (have_dropped())
		sooner(ms, mx.tick, t);
	return (n);
}

/* The work pfd's n answers say, and the clock's. */
static void
run(const struct pollfd *pfd, int n)
{
	uint64_t	t;
	int		i, k, room = 0, heard = 0;

	for (k = 0; k < n; k++) {
		if (pfd[k].revents == 0)
			continue;
		if (pfd[k].fd == mx.pcm) {
			room = 1;	/* or its error, which the write says */
			continue;
		}
		if (pfd[k].fd == mx.cap) {
			heard = 1;	/* or its error, which the read says */
			continue;
		}
		for (i = 0; i < MIX_SRC_MAX; i++)
			if (mx.src[i].fd == pfd[k].fd) {
				recv_one(i);
				break;
			}
	}
	/*
	 * Open while a source is: a codec's wake from its power save takes
	 * up to a second, and a guest's write with a small buffer fails
	 * after 100 ms with no period taken (ALSA's wait_for_avail).  So
	 * the card opens as the session starts, never as it plays.
	 */
	if (mx.pcm < 0 && mx.card >= 0 && !mx.refused && have_src() &&
	    pcm_open() == 0)
		room = 1;		/* prepared: the whole buffer free */
	if (mx.pcm >= 0 && (room || !have_src()))
		play();
	/* The capture open only while the microphone is on for a session. */
	if (mx.cap >= 0 && heard)
		hear();
	if (mx.cap >= 0 && (mx.mic < 0 || mx.card < 0))
		cap_close();
	if (mx.cap < 0 && mx.mic >= 0 && mx.card >= 0 && !mx.cap_refused)
		(void)cap_open();
	t = now_ns();
	streams(t);
	drop(t);
}

/*
 * The mixer's thread: the sources, the PCM and the clock, polled under
 * no lock, served under it.  A byte on the wake pipe is a change from
 * the monitor's loop: a source, a yank, the card.
 */
static void *
mixer(void *arg)
{
	struct pollfd	pfd[MIX_SRC_MAX + 3];
	char		b[64];
	int		n, ms;

	(void)arg;
	for (;;) {
		(void)pthread_mutex_lock(&mx.mtx);
		n = fds(pfd + 1, MIX_SRC_MAX + 2, &ms);
		(void)pthread_mutex_unlock(&mx.mtx);
		pfd[0].fd = mx.wake[0];
		pfd[0].events = POLLIN;
		pfd[0].revents = 0;
		if (poll(pfd, (nfds_t)n + 1, ms) < 0 && errno != EINTR) {
			warn("monitor: sound: the mixer's poll");
			return (NULL);
		}
		if (pfd[0].revents != 0)
			(void)read(mx.wake[0], b, sizeof(b));
		(void)pthread_mutex_lock(&mx.mtx);
		run(pfd + 1, n);
		(void)pthread_mutex_unlock(&mx.mtx);
	}
}

static void
wake(void)
{
	(void)write(mx.wake[1], "", 1);
}

int
mix_start(const char *devdir)
{
	int	i, rv;

	memset(&mx, 0, sizeof(mx));
	(void)pthread_mutex_init(&mx.mtx, NULL);
	mx.devdir = devdir;
	mx.card = mx.pcm = mx.cap = mx.mic = -1;
	mx.heard.op = SND_REC;
	mx.heard.frames = SND_PERIOD_FRAMES;
	for (i = 0; i < MIX_SRC_MAX; i++)
		mx.src[i].fd = mx.src[i].wfd = mx.src[i].mfd = -1;
	if (pipe2(mx.wake, O_CLOEXEC | O_NONBLOCK) != 0) {
		warn("monitor: sound: the mixer's pipe");
		return (-1);
	}
	if ((rv = pthread_create(&mx.th, NULL, mixer, NULL)) != 0) {
		warnx("monitor: sound: the mixer: %s", strerror(rv));
		return (-1);
	}
	return (0);
}

int
mix_add(int slot, int fd)
{
	int	rv;

	(void)pthread_mutex_lock(&mx.mtx);
	rv = src_add(slot, fd, -1, -1);
	(void)pthread_mutex_unlock(&mx.mtx);
	wake();
	return (rv);
}

int
mix_add_stream(int slot, int fd, int wfd, int mfd)
{
	int	rv;

	if (wfd < 0)
		return (-1);
	(void)pthread_mutex_lock(&mx.mtx);
	rv = src_add(slot, fd, wfd, mfd);
	(void)pthread_mutex_unlock(&mx.mtx);
	wake();
	return (rv);
}

/* A FIFO made at path, its session's own (uid, gid, 0600): 0, or -1. */
static int
fifo_make(const char *path, uid_t uid, gid_t gid)
{
	(void)unlink(path);
	if (mkfifo(path, 0600) == 0 && lchown(path, uid, gid) == 0)
		return (0);
	return (-1);
}

int
mix_add_fifo(int slot, const char *path, const char *mic, uid_t uid,
    gid_t gid)
{
	int	rfd = -1, wfd = -1, mfd = -1, e;

	if (fifo_make(path, uid, gid) == 0 && fifo_make(mic, uid, gid) == 0 &&
	    (rfd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC |
	    O_NOFOLLOW)) >= 0 && (wfd = open(path, O_WRONLY | O_NONBLOCK |
	    O_CLOEXEC | O_NOFOLLOW)) >= 0 && (mfd = open(mic, O_RDWR |
	    O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW)) >= 0 &&
	    mix_add_stream(slot, rfd, wfd, mfd) == 0)
		return (0);
	e = errno;
	if (rfd >= 0)
		(void)close(rfd);
	if (wfd >= 0)
		(void)close(wfd);
	if (mfd >= 0)
		(void)close(mfd);
	(void)unlink(path);
	(void)unlink(mic);
	errno = e;
	return (-1);
}

void
mix_end(int slot)
{
	(void)pthread_mutex_lock(&mx.mtx);
	src_end(slot);
	(void)pthread_mutex_unlock(&mx.mtx);
	wake();
}

void
mix_set(int slot, int on)
{
	(void)pthread_mutex_lock(&mx.mtx);
	src_set(slot, on);
	(void)pthread_mutex_unlock(&mx.mtx);
	wake();
}

int
mix_get(int slot)
{
	int	rv;

	(void)pthread_mutex_lock(&mx.mtx);
	rv = src_get(slot);
	(void)pthread_mutex_unlock(&mx.mtx);
	return (rv);
}

/*
 * The microphone FIFO's periods no reader took: the ones from before the
 * microphone was on for it.  Read off through the mixer's own end, as
 * much as the FIFO holds and no more: its session can write there too.
 */
static void
mic_flush(struct mix_src *s)
{
	uint8_t	b[SND_PERIOD_BYTES];
	int	n;

	if (s->mfd < 0)
		return;
	for (n = fcntl(s->mfd, F_GETPIPE_SZ); n > 0 &&
	    read(s->mfd, b, sizeof(b)) > 0; n -= (int)sizeof(b))
		;
}

int
mix_mic(int slot)
{
	int	rv = 0;

	(void)pthread_mutex_lock(&mx.mtx);
	if (slot >= 0 && (slot >= MIX_SRC_MAX || mx.src[slot].fd < 0))
		rv = -1;
	else if (slot != mx.mic) {
		cap_close();
		mx.mic = slot;
		mx.cap_refused = 0;
		if (slot >= 0)
			mic_flush(&mx.src[slot]);
	}
	(void)pthread_mutex_unlock(&mx.mtx);
	wake();
	return (rv);
}

int
mix_mic_get(void)
{
	int	rv;

	(void)pthread_mutex_lock(&mx.mtx);
	rv = mx.mic;
	(void)pthread_mutex_unlock(&mx.mtx);
	return (rv);
}

void
mix_card(int card)
{
	(void)pthread_mutex_lock(&mx.mtx);
	card_set(card);
	(void)pthread_mutex_unlock(&mx.mtx);
	wake();
}

int
mix_tone(void)
{
	int	rv = -1;

	(void)pthread_mutex_lock(&mx.mtx);
	if (mx.card >= 0) {
		/* What failed, tried again: the amps are the open's. */
		if (mx.amp)
			pcm_close();
		mx.refused = 0;
		mx.tone = MIX_TONE;
		rv = 0;
	}
	(void)pthread_mutex_unlock(&mx.mtx);
	wake();
	return (rv);
}

int
mix_out(void)
{
	int	rv;

	(void)pthread_mutex_lock(&mx.mtx);
	if (mx.gone)
		rv = HELPER_SOUND_OUT_GONE;
	else if (mx.card < 0)
		rv = HELPER_SOUND_OUT_NONE;
	else if (mx.refused)
		rv = HELPER_SOUND_OUT_REFUSED;
	else if (mx.amp)
		rv = HELPER_SOUND_OUT_AMP;
	else if (mx.pcm >= 0 && mx.sounded != 0 &&
	    now_ns() - mx.sounded < MIX_SOUNDS_NS)
		rv = HELPER_SOUND_OUT_PLAYING;
	else
		rv = HELPER_SOUND_OUT_READY;
	(void)pthread_mutex_unlock(&mx.mtx);
	return (rv);
}
