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
 * wavpeak -- what a wav file qemu's wav audiodev wrote holds, for
 * check-sound (test_sound_boot.sh): its rate, its frames, its peak, the
 * milliseconds of its loud frames (a sample past WAV_LOUD), and the
 * left channel's tone in Hz over those, from its rising zero crossings.
 * One line: "rate R frames F peak P loud_ms L hz H".  S16_LE stereo
 * alone; another file exits 1.
 */

#include <err.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WAV_LOUD	1000

static uint32_t
le32(const uint8_t *p)
{
	return ((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24);
}

static uint16_t
le16(const uint8_t *p)
{
	return ((uint16_t)(p[0] | p[1] << 8));
}

int
main(int argc, char *argv[])
{
	uint8_t		 h[12], c[8], fmt[16], s[4];
	uint32_t	 len, rate = 0;
	uint64_t	 frames = 0, loud = 0, rises = 0;
	int16_t		 l, r, prev = 0;
	int		 peak = 0, a, fmt_ok = 0;
	FILE		*f;

	if (argc != 2)
		errx(1, "usage: wavpeak file.wav");
	if ((f = fopen(argv[1], "rb")) == NULL)
		err(1, "%s", argv[1]);
	if (fread(h, 1, sizeof(h), f) != sizeof(h) ||
	    memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0)
		errx(1, "%s: not a wav", argv[1]);
	/* The chunks to "data"; qemu's length fields may be 0 if cut. */
	for (;;) {
		if (fread(c, 1, sizeof(c), f) != sizeof(c))
			errx(1, "%s: no data chunk", argv[1]);
		len = le32(c + 4);
		if (memcmp(c, "data", 4) == 0)
			break;
		if (memcmp(c, "fmt ", 4) == 0 && len >= sizeof(fmt)) {
			if (fread(fmt, 1, sizeof(fmt), f) != sizeof(fmt))
				errx(1, "%s: short fmt", argv[1]);
			rate = le32(fmt + 4);
			fmt_ok = le16(fmt) == 1 && le16(fmt + 2) == 2 &&
			    le16(fmt + 14) == 16;
			len -= sizeof(fmt);
		}
		if (fseek(f, (long)len, SEEK_CUR) != 0)
			errx(1, "%s: cut", argv[1]);
	}
	if (!fmt_ok || rate == 0)
		errx(1, "%s: not S16_LE stereo", argv[1]);
	while (fread(s, 1, sizeof(s), f) == sizeof(s)) {
		l = (int16_t)le16(s);
		r = (int16_t)le16(s + 2);
		frames++;
		a = abs(l) > abs(r) ? abs(l) : abs(r);
		if (a > peak)
			peak = a;
		if (a > WAV_LOUD) {
			loud++;
			if (prev < 0 && l >= 0)
				rises++;
		}
		prev = l;
	}
	(void)fclose(f);
	printf("rate %u frames %llu peak %d loud_ms %llu hz %llu\n", rate,
	    (unsigned long long)frames, peak,
	    (unsigned long long)(loud * 1000 / rate),
	    (unsigned long long)(loud > 0 ? rises * rate / loud : 0));
	return (0);
}
