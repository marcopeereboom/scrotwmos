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
 * ct_tone -- check-sound's container (test_sound_boot.sh, the ct leg).
 * Never shipped.  It writes what PipeWire's pipe-tunnel sink writes:
 * raw S16_LE, 48 kHz, stereo, at the real-time pace, CT_S seconds of a
 * 1 kHz tone, to the FIFO the monitor binds in at /tmp/swm/sound; and,
 * CT_QUIET_S later, a click, two periods of it and no more.  Then
 * it reads CT_REC_S seconds from the microphone's FIFO, /tmp/swm/mic, as
 * PipeWire's source does.  It says what it wrote, and what it heard as
 * l2_snd says it, and exits.  Static.
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CT_FIFO		"/tmp/swm/sound"
#define CT_MIC		"/tmp/swm/mic"
#define CT_S		3
#define CT_QUIET_S	1
#define CT_REC_S	2
#define CT_LOUD		1000		/* wavpeak's WAV_LOUD */
#define CT_RATE		48000
#define CT_PERIOD	480		/* 10 ms */
#define CT_AMP		8000

/* CT_REC_S seconds of the microphone's FIFO, or what came: said. */
static void
hear(void)
{
	struct pollfd	pf;
	int16_t		buf[CT_PERIOD * 2], prev = 0;
	long		got = 0, loud = 0, rises = 0, f, n;
	int		fd, peak = 0, a, l, r;
	struct timespec	t0, t;

	if ((fd = open(CT_MIC, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0) {
		printf("cttone: FAIL %s: %s\n", CT_MIC, strerror(errno));
		return;
	}
	(void)clock_gettime(CLOCK_MONOTONIC, &t0);
	pf.fd = fd;
	pf.events = POLLIN;
	while (got < (long)CT_REC_S * CT_RATE) {
		(void)clock_gettime(CLOCK_MONOTONIC, &t);
		if (t.tv_sec - t0.tv_sec > 2 * CT_REC_S)
			break;
		if (poll(&pf, 1, 100) <= 0)
			continue;
		/* Whole frames: the monitor writes whole periods. */
		if ((n = read(fd, buf, sizeof(buf))) <= 0)
			continue;
		for (f = 0; f < n / 4; f++) {
			l = buf[2 * f];
			r = buf[2 * f + 1];
			a = abs(l) > abs(r) ? abs(l) : abs(r);
			if (a > peak)
				peak = a;
			if (a > CT_LOUD) {
				loud++;
				if (prev < 0 && l >= 0)
					rises++;
			}
			prev = (int16_t)l;
		}
		got += n / 4;
	}
	(void)close(fd);
	printf("cttone: heard %ld frames peak %d loud_ms %ld hz %ld\n", got,
	    peak, loud * 1000 / CT_RATE, loud > 0 ? rises * CT_RATE / loud :
	    0);
}

int
main(void)
{
	struct timespec	t;
	int16_t		buf[CT_PERIOD * 2];
	long		f, wrote = 0;
	int		fd;

	setvbuf(stdout, NULL, _IONBF, 0);
	if ((fd = open(CT_FIFO, O_WRONLY | O_CLOEXEC)) < 0) {
		printf("cttone: FAIL %s: %s\n", CT_FIFO, strerror(errno));
		return (1);
	}
	for (f = 0; f < CT_PERIOD; f++)
		buf[2 * f] = buf[2 * f + 1] = (f % 48) < 24 ? CT_AMP : -CT_AMP;
	(void)clock_gettime(CLOCK_MONOTONIC, &t);
	while (wrote < (long)CT_S * CT_RATE) {
		if (write(fd, buf, sizeof(buf)) != (ssize_t)sizeof(buf)) {
			printf("cttone: FAIL write: %s\n", strerror(errno));
			return (1);
		}
		wrote += CT_PERIOD;
		t.tv_nsec += 10000000L;
		if (t.tv_nsec >= 1000000000L) {
			t.tv_sec++;
			t.tv_nsec -= 1000000000L;
		}
		(void)clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL);
	}
	printf("cttone: wrote %ld frames\n", wrote);
	(void)sleep(CT_QUIET_S);
	for (f = 0; f < 2; f++)
		if (write(fd, buf, sizeof(buf)) != (ssize_t)sizeof(buf)) {
			printf("cttone: FAIL click: %s\n", strerror(errno));
			return (1);
		}
	hear();
	return (0);
}
