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
 * l2_snd -- the /init of check-sound's guest (test_sound_boot.sh).  Never
 * shipped.  It plays L2SND_S seconds of a 1 kHz tone on the guest's
 * virtio-snd card, card 0, as ALSA's own ioctls do: S16_LE, 48 kHz,
 * stereo, periods of 1024 frames.  It says what it played on its
 * console, then powers off.  Static.
 */

#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sound/asound.h>

#define L2SND_PCM	"/dev/snd/pcmC0D0p"
#define L2SND_S		3
#define L2SND_RATE	48000
#define L2SND_PERIOD	1024
#define L2SND_AMP	8000		/* a quarter of full scale */
#define L2SND_WAIT_S	10

#define HWM(p, k)	(&(p)->masks[(k) - SNDRV_PCM_HW_PARAM_FIRST_MASK])
#define HWI(p, k)	(&(p)->intervals[(k) - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL])

static void
off(void)
{
	sync();
	(void)reboot(RB_POWER_OFF);
	for (;;)
		pause();
}

static void
one_mask(struct snd_mask *m, unsigned int bit)
{
	memset(m, 0, sizeof(*m));
	m->bits[bit / 32] = 1U << (bit % 32);
}

static void
one_int(struct snd_interval *i, unsigned int v)
{
	memset(i, 0, sizeof(*i));
	i->min = i->max = v;
	i->integer = 1;
}

int
main(void)
{
	struct snd_pcm_hw_params	hw;
	struct snd_xferi		x;
	struct timespec			ts = { 0, 100000000 };
	int16_t				buf[L2SND_PERIOD * 2];
	long				played = 0, f;
	int				fd = -1, k, i;

	(void)mkdir("/dev", 0755);
	(void)mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	if ((fd = open("/dev/hvc0", O_WRONLY)) >= 0) {
		(void)dup2(fd, STDOUT_FILENO);
		(void)dup2(fd, STDERR_FILENO);
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	for (k = 0; k < L2SND_WAIT_S * 10 && (fd = open(L2SND_PCM,
	    O_RDWR | O_CLOEXEC)) < 0; k++)
		(void)nanosleep(&ts, NULL);
	if (fd < 0) {
		printf("l2snd: FAIL no %s: %s\n", L2SND_PCM, strerror(errno));
		off();
	}
	memset(&hw, 0, sizeof(hw));
	for (k = SNDRV_PCM_HW_PARAM_FIRST_MASK;
	    k <= SNDRV_PCM_HW_PARAM_LAST_MASK; k++)
		memset(HWM(&hw, k), 0xff, sizeof(struct snd_mask));
	for (k = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL;
	    k <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; k++)
		HWI(&hw, k)->max = UINT_MAX;
	one_mask(HWM(&hw, SNDRV_PCM_HW_PARAM_ACCESS),
	    SNDRV_PCM_ACCESS_RW_INTERLEAVED);
	one_mask(HWM(&hw, SNDRV_PCM_HW_PARAM_FORMAT), SNDRV_PCM_FORMAT_S16_LE);
	one_mask(HWM(&hw, SNDRV_PCM_HW_PARAM_SUBFORMAT),
	    SNDRV_PCM_SUBFORMAT_STD);
	one_int(HWI(&hw, SNDRV_PCM_HW_PARAM_CHANNELS), 2);
	one_int(HWI(&hw, SNDRV_PCM_HW_PARAM_RATE), L2SND_RATE);
	one_int(HWI(&hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE), L2SND_PERIOD);
	one_int(HWI(&hw, SNDRV_PCM_HW_PARAM_PERIODS), 4);
	hw.rmask = ~0U;
	if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) != 0 ||
	    ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) != 0) {
		printf("l2snd: FAIL params: %s\n", strerror(errno));
		off();
	}
	/* A square wave: 24 frames up, 24 down, 1 kHz at 48 kHz. */
	for (f = 0; f < L2SND_PERIOD; f++)
		buf[2 * f] = buf[2 * f + 1] = (f % 48) < 24 ? L2SND_AMP :
		    -L2SND_AMP;
	for (i = 0; played < (long)L2SND_S * L2SND_RATE; i++) {
		memset(&x, 0, sizeof(x));
		x.buf = buf;
		x.frames = L2SND_PERIOD;
		if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) != 0) {
			if (errno == EPIPE &&
			    ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) == 0) {
				printf("l2snd: underrun\n");
				continue;
			}
			printf("l2snd: FAIL write: %s\n", strerror(errno));
			off();
		}
		played += (long)x.result;
	}
	if (ioctl(fd, SNDRV_PCM_IOCTL_DRAIN) != 0)
		printf("l2snd: FAIL drain: %s\n", strerror(errno));
	printf("l2snd: played %ld frames\n", played);
	(void)close(fd);
	off();
	return (0);
}
