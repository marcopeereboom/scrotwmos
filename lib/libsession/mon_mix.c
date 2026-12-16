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

#include "lib/libsession/mon_mix.h"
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

/* The PCM's buffer, in periods: 40 ms. */
#define MIX_PERIODS	4

struct mix_src {
	int		fd;		/* -1: no source */
	int		wfd;		/* a stream's FIFO's own write end */
	int		stream;		/* raw bytes, no credits: a container's */
	uint32_t	fill;		/* a stream's bytes of its next period */
	int		on;
	uint32_t	first, n;	/* the periods held, a ring */
	int16_t		q[SND_WINDOW][SND_PERIOD_FRAMES * SND_CHANNELS];
};

static struct {
	pthread_mutex_t	 mtx;
	pthread_t	 th;
	int		 wake[2];	/* a change -> the thread */
	const char	*devdir;
	int		 card;
	int		 pcm;		/* -1 closed */
	int		 refused;	/* the open's failure said */
	uint64_t	 tick;		/* the next dropped period */
	struct mix_src	 src[MIX_SRC_MAX];
	struct snd_play	 rec;
	int16_t		 out[SND_PERIOD_FRAMES * SND_CHANNELS];
} mx;

static uint64_t
now_ns(void)
{
	struct timespec	ts;

	(void)clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec);
}

static void	src_end(int);

static int
src_add(int slot, int fd, int wfd)
{
	struct mix_src	*s;

	if (slot < 0 || slot >= MIX_SRC_MAX || mx.src[slot].fd >= 0)
		return (-1);
	s = &mx.src[slot];
	s->fd = fd;
	s->wfd = wfd;
	s->stream = wfd >= 0;
	s->fill = 0;
	s->on = 1;
	s->first = s->n = 0;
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
	mx.src[slot].fd = mx.src[slot].wfd = -1;
	mx.src[slot].n = 0;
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
card_set(int card)
{
	if (card == mx.card)
		return;
	pcm_close();
	mx.card = card;
	mx.refused = 0;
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

/*
 * The card's PCM open, set to the one format, period and buffer, and
 * prepared: 0, or -1 (said once a card).
 */
static int
pcm_open(void)
{
	struct snd_pcm_hw_params	hw;
	struct snd_pcm_sw_params	sw;
	char				p[PATH_MAX];
	int				v = SNDRV_PCM_VERSION, k;

	if (snprintf(p, sizeof(p), "%s/snd/pcmC%dD0p", mx.devdir, mx.card) >=
	    (int)sizeof(p) || (mx.pcm = open(p, O_RDWR | O_NONBLOCK |
	    O_CLOEXEC | O_NOFOLLOW)) < 0)
		goto bad;
	memset(&hw, 0, sizeof(hw));
	for (k = SNDRV_PCM_HW_PARAM_FIRST_MASK;
	    k <= SNDRV_PCM_HW_PARAM_LAST_MASK; k++)
		memset(HWM(&hw, k), 0xff, sizeof(struct snd_mask));
	for (k = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL;
	    k <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; k++)
		HWI(&hw, k)->max = UINT_MAX;
	mask_one(HWM(&hw, SNDRV_PCM_HW_PARAM_ACCESS),
	    SNDRV_PCM_ACCESS_RW_INTERLEAVED);
	mask_one(HWM(&hw, SNDRV_PCM_HW_PARAM_FORMAT), SNDRV_PCM_FORMAT_S16_LE);
	mask_one(HWM(&hw, SNDRV_PCM_HW_PARAM_SUBFORMAT),
	    SNDRV_PCM_SUBFORMAT_STD);
	interval_one(HWI(&hw, SNDRV_PCM_HW_PARAM_CHANNELS), SND_CHANNELS);
	interval_one(HWI(&hw, SNDRV_PCM_HW_PARAM_RATE), SND_RATE);
	interval_one(HWI(&hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE),
	    SND_PERIOD_FRAMES);
	interval_one(HWI(&hw, SNDRV_PCM_HW_PARAM_PERIODS), MIX_PERIODS);
	hw.rmask = ~0U;
	memset(&sw, 0, sizeof(sw));
	sw.avail_min = SND_PERIOD_FRAMES;
	sw.start_threshold = 2 * SND_PERIOD_FRAMES;
	sw.stop_threshold = MIX_PERIODS * SND_PERIOD_FRAMES;
	sw.period_step = 1;
	sw.proto = SNDRV_PCM_VERSION;
	if (ioctl(mx.pcm, SNDRV_PCM_IOCTL_USER_PVERSION, &v) != 0 ||
	    ioctl(mx.pcm, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) != 0 ||
	    ioctl(mx.pcm, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) != 0 ||
	    ioctl(mx.pcm, SNDRV_PCM_IOCTL_PREPARE) != 0)
		goto bad;
	warnx("monitor: sound: card %d playing", mx.card);
	return (0);
bad:
	if (!mx.refused)
		warn("monitor: sound: card %d's PCM", mx.card);
	mx.refused = 1;
	if (mx.pcm >= 0)
		(void)close(mx.pcm);
	mx.pcm = -1;
	return (-1);
}

/* One credit to s: its period taken.  A peer gone ends it. */
static void
take(int slot)
{
	struct mix_src		*s = &mx.src[slot];
	struct snd_credit	 c;

	s->first = (s->first + 1) % SND_WINDOW;
	s->n--;
	if (s->stream)
		return;
	c.op = SND_CREDIT;
	c.n = 1;
	if (send(s->fd, &c, sizeof(c), MSG_DONTWAIT | MSG_NOSIGNAL) !=
	    (ssize_t)sizeof(c))
		src_end(slot);
}

/*
 * A stream's bytes, as they came: each whole period held, the oldest
 * dropped when the window is full (its writer runs on its own clock).
 * XXX: the container's clock and the card's drift apart; each drift of a
 * period drops one, or plays a period of silence.
 */
static void
read_stream(int slot)
{
	struct mix_src	*s = &mx.src[slot];
	uint8_t		*at;
	ssize_t		 r;

	for (;;) {
		at = (uint8_t *)s->q[(s->first + s->n) % SND_WINDOW] + s->fill;
		r = read(s->fd, at, SND_PERIOD_BYTES - s->fill);
		if (r <= 0)
			return;		/* EAGAIN, or no writer: ours stays */
		s->fill += (uint32_t)r;
		if (s->fill < SND_PERIOD_BYTES)
			continue;
		s->fill = 0;
		if (s->n == SND_WINDOW) {
			memcpy(s->q[s->first], s->q[(s->first + s->n) %
			    SND_WINDOW], sizeof(s->q[0]));
			s->first = (s->first + 1) % SND_WINDOW;
		} else
			s->n++;
	}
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
	memcpy(s->q[(s->first + s->n) % SND_WINDOW], mx.rec.pcm,
	    sizeof(s->q[0]));
	s->n++;
}

/* 1 when a source the clock takes has a period: yanked, or no card. */
static int
have_dropped(void)
{
	int	i;

	for (i = 0; i < MIX_SRC_MAX; i++)
		if (mx.src[i].fd >= 0 && mx.src[i].n > 0 &&
		    (!mx.src[i].on || mx.card < 0 || mx.refused))
			return (1);
	return (0);
}

/*
 * One period of every source on that has one, summed and clipped into
 * mx.out, each taken; silence when none has.
 */
static void
mix_one(void)
{
	int32_t	sum[SND_PERIOD_FRAMES * SND_CHANNELS];
	size_t	k;
	int	i;
	struct mix_src *s;

	memset(sum, 0, sizeof(sum));
	for (i = 0; i < MIX_SRC_MAX; i++) {
		s = &mx.src[i];
		if (s->fd < 0 || !s->on || s->n == 0)
			continue;
		for (k = 0; k < SND_PERIOD_FRAMES * SND_CHANNELS; k++)
			sum[k] += s->q[s->first][k];
		take(i);
	}
	for (k = 0; k < SND_PERIOD_FRAMES * SND_CHANNELS; k++)
		mx.out[k] = (int16_t)(sum[k] > INT16_MAX ? INT16_MAX :
		    sum[k] < INT16_MIN ? INT16_MIN : sum[k]);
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

/* 1 when the mixer holds a source, on or yanked. */
static int
have_src(void)
{
	int	i;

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
	}
}

/* The clock's periods: one of each dropped source's, each tick due. */
static void
drop(uint64_t t)
{
	int	i;
	struct mix_src *s;

	if (!have_dropped()) {
		mx.tick = t;
		return;
	}
	/* Late by more than a period (the first, a stall): from now. */
	if (mx.tick + SND_PERIOD_NS < t)
		mx.tick = t;
	while (mx.tick <= t) {
		for (i = 0; i < MIX_SRC_MAX; i++) {
			s = &mx.src[i];
			if (s->fd >= 0 && s->n > 0 &&
			    (!s->on || mx.card < 0 || mx.refused))
				take(i);
		}
		mx.tick += SND_PERIOD_NS;
	}
}

/*
 * The descriptors to poll into pfd, at most max: their count.  *ms the
 * timeout the mixer wants, -1 none.
 */
static int
fds(struct pollfd *pfd, int max, int *ms)
{
	uint64_t	t;
	int		i, n = 0;

	for (i = 0; i < MIX_SRC_MAX && n < max; i++) {
		if (mx.src[i].fd < 0)
			continue;
		pfd[n].fd = mx.src[i].fd;
		pfd[n].events = POLLIN;
		pfd[n++].revents = 0;
	}
	if (mx.pcm >= 0 && n < max) {
		pfd[n].fd = mx.pcm;
		pfd[n].events = POLLOUT;
		pfd[n++].revents = 0;
	}
	*ms = -1;
	if (have_dropped()) {
		t = now_ns();
		*ms = mx.tick > t ? (int)((mx.tick - t) / 1000000) + 1 : 0;
	}
	return (n);
}

/* The work pfd's n answers say, and the clock's. */
static void
run(const struct pollfd *pfd, int n)
{
	uint64_t	t;
	int		i, k, room = 0;

	for (k = 0; k < n; k++) {
		if (pfd[k].revents == 0)
			continue;
		if (pfd[k].fd == mx.pcm) {
			room = 1;	/* or its error, which the write says */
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
	t = now_ns();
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
	struct pollfd	pfd[MIX_SRC_MAX + 2];
	char		b[64];
	int		n, ms;

	(void)arg;
	for (;;) {
		(void)pthread_mutex_lock(&mx.mtx);
		n = fds(pfd + 1, MIX_SRC_MAX + 1, &ms);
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
	mx.card = mx.pcm = -1;
	for (i = 0; i < MIX_SRC_MAX; i++)
		mx.src[i].fd = mx.src[i].wfd = -1;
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
	rv = src_add(slot, fd, -1);
	(void)pthread_mutex_unlock(&mx.mtx);
	wake();
	return (rv);
}

int
mix_add_stream(int slot, int fd, int wfd)
{
	int	rv;

	if (wfd < 0)
		return (-1);
	(void)pthread_mutex_lock(&mx.mtx);
	rv = src_add(slot, fd, wfd);
	(void)pthread_mutex_unlock(&mx.mtx);
	wake();
	return (rv);
}

int
mix_add_fifo(int slot, const char *path, uid_t uid, gid_t gid)
{
	int	rfd = -1, wfd = -1, e;

	(void)unlink(path);
	if (mkfifo(path, 0600) == 0 && lchown(path, uid, gid) == 0 &&
	    (rfd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC |
	    O_NOFOLLOW)) >= 0 && (wfd = open(path, O_WRONLY | O_NONBLOCK |
	    O_CLOEXEC | O_NOFOLLOW)) >= 0 && mix_add_stream(slot, rfd,
	    wfd) == 0)
		return (0);
	e = errno;
	if (rfd >= 0)
		(void)close(rfd);
	if (wfd >= 0)
		(void)close(wfd);
	(void)unlink(path);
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

void
mix_card(int card)
{
	(void)pthread_mutex_lock(&mx.mtx);
	card_set(card);
	(void)pthread_mutex_unlock(&mx.mtx);
	wake();
}
