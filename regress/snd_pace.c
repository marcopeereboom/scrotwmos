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
 * snd_pace -- check-sound's sound card kept to the clock
 * (test_sound_boot.sh).  Never shipped.  A library qemu is started with
 * (LD_PRELOAD).
 *
 * qemu's sound goes to and comes from files there, through ALSA's file
 * plugin on its null one, which takes and gives all that is asked for at
 * once.  qemu's HD Audio codec then finds its buffer always empty, or
 * full, takes the clock for slow, and sets it on by 4 ms at each look: a
 * card about 1.4 times too fast.  So the room qemu is told of
 * (snd_pcm_avail_update) and the frames it gets (snd_pcm_readi) are a
 * real card's: SP_RATE frames a second, by CLOCK_MONOTONIC, and at most
 * the buffer.  The file plugin calls the same functions for its null one:
 * those calls go through as they are.
 */

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#define SP_RATE		48000
#define SP_PCMS		8
#define SP_CAPTURE	4096	/* the capture's buffer, frames */

/* alsa-lib's, whose headers the build does not need. */
long	snd_pcm_avail_update(void *);
long	snd_pcm_writei(void *, const void *, unsigned long);
long	snd_pcm_readi(void *, void *, unsigned long);

static struct {
	void		*pcm;
	uint64_t	 t0;	/* ns: frame 0 at the card */
	int64_t		 done;	/* frames written, or read */
} sp[SP_PCMS];
static pthread_mutex_t	mtx = PTHREAD_MUTEX_INITIALIZER;
static __thread int	inside;		/* alsa-lib's own calls */

static uint64_t
now_ns(void)
{
	struct timespec	ts;

	(void)clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec);
}

/* pcm's slot, its clock from now when it is new. */
static int
slot(void *pcm)
{
	int	i;

	for (i = 0; i < SP_PCMS && sp[i].pcm != NULL; i++)
		if (sp[i].pcm == pcm)
			return (i);
	if (i == SP_PCMS)
		abort();
	sp[i].pcm = pcm;
	sp[i].t0 = now_ns();
	return (i);
}

/* The frames the card has played of pcm, or recorded for it, by now. */
static int64_t
at(int i)
{
	return ((int64_t)((now_ns() - sp[i].t0) / 1000 * SP_RATE / 1000000));
}

/* n frames written or read, when it is no error. */
static long
moved(void *pcm, long n)
{
	(void)pthread_mutex_lock(&mtx);
	if (n > 0)
		sp[slot(pcm)].done += n;
	(void)pthread_mutex_unlock(&mtx);
	return (n);
}

/* Playback's alone: qemu reads a capture and does not ask first. */
long
snd_pcm_avail_update(void *pcm)
{
	static long	(*real)(void *);
	long		 buffer;
	int64_t		 now;
	int		 i;

	if (real == NULL)
		*(void **)&real = dlsym(RTLD_NEXT, "snd_pcm_avail_update");
	/* The null plugin's: its whole buffer, always. */
	inside++;
	buffer = real(pcm);
	inside--;
	if (inside || buffer <= 0)
		return (buffer);
	(void)pthread_mutex_lock(&mtx);
	i = slot(pcm);
	now = at(i);
	/* Run dry, it goes on from here. */
	if (now > sp[i].done)
		sp[i].done = now;
	buffer -= (long)(sp[i].done - now);
	(void)pthread_mutex_unlock(&mtx);
	return (buffer > 0 ? buffer : 0);
}

long
snd_pcm_writei(void *pcm, const void *b, unsigned long n)
{
	static long	(*real)(void *, const void *, unsigned long);
	long		 r;

	if (real == NULL)
		*(void **)&real = dlsym(RTLD_NEXT, "snd_pcm_writei");
	inside++;
	r = real(pcm, b, n);
	inside--;
	return (inside ? r : moved(pcm, r));
}

long
snd_pcm_readi(void *pcm, void *b, unsigned long n)
{
	static long	(*real)(void *, void *, unsigned long);
	int64_t		 have;
	long		 r;
	int		 i;

	if (real == NULL)
		*(void **)&real = dlsym(RTLD_NEXT, "snd_pcm_readi");
	if (inside)
		return (real(pcm, b, n));
	(void)pthread_mutex_lock(&mtx);
	i = slot(pcm);
	/* Run over, the oldest frames are lost. */
	if (at(i) - sp[i].done > SP_CAPTURE)
		sp[i].done = at(i) - SP_CAPTURE;
	have = at(i) - sp[i].done;
	(void)pthread_mutex_unlock(&mtx);
	if (have <= 0)
		return (-EAGAIN);
	inside++;
	r = real(pcm, b, (unsigned long)have < n ? (unsigned long)have : n);
	inside--;
	return (moved(pcm, r));
}
