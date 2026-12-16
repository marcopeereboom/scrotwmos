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
 * 1 kHz tone, to the FIFO the monitor binds in at /run/swm/sound.  It
 * says what it wrote and exits.  Static.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CT_FIFO		"/run/swm/sound"
#define CT_S		3
#define CT_RATE		48000
#define CT_PERIOD	480		/* 10 ms */
#define CT_AMP		8000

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
	return (0);
}
