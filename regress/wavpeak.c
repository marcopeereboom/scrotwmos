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
 * One line: "rate R frames F peak P loud_ms L hz H gaps G gap_ms N
 * last_ms M": the silences of WAV_GAP_MIN to WAV_GAP_MAX ms between two
 * loud frames, and their time; and the time from the first loud frame
 * after a longer silence, or the first of all, to the last.  Each hz asked for
 * adds " tH_ms N", the milliseconds that hold that tone whatever plays
 * with it, and two add " both_ms N", those that hold both at once: by
 * the Goertzel sum of each WAV_WIN ms, which holds whole cycles of any
 * multiple of 100 Hz.  S16_LE stereo alone; another file exits 1.
 */

#include <err.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WAV_LOUD	1000
#define WAV_WIN		10	/* ms */
#define WAV_TONE	4000	/* a tone's amplitude, at least */
#define WAV_TONES	2
#define WAV_GAP_MIN	2	/* ms: longer than a tone's own zeros */
#define WAV_GAP_MAX	400	/* ms: past it, one sound's end */

/* The amplitude of hz in the n samples whose Goertzel state is s1, s2. */
static double
tone_amp(double s1, double s2, double coeff, uint32_t n)
{
	return (2 * sqrt(s1 * s1 + s2 * s2 - coeff * s1 * s2) / n);
}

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
	double		 coeff[WAV_TONES], s1[WAV_TONES] = { 0 };
	double		 s2[WAV_TONES] = { 0 }, s0;
	uint64_t	 held[WAV_TONES] = { 0 }, both = 0;
	uint64_t	 end = 0, start = 0, gaps = 0, gap = 0, d;
	uint32_t	 win;
	int		 i, n, nt = argc - 2;

	if (argc < 2 || nt > WAV_TONES)
		errx(1, "usage: wavpeak file.wav [hz [hz]]");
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
	win = rate * WAV_WIN / 1000;
	for (i = 0; i < nt; i++)
		coeff[i] = 2 * cos(2 * M_PI * atoi(argv[i + 2]) / rate);
	while (fread(s, 1, sizeof(s), f) == sizeof(s)) {
		l = (int16_t)le16(s);
		r = (int16_t)le16(s + 2);
		frames++;
		a = abs(l) > abs(r) ? abs(l) : abs(r);
		if (a > peak)
			peak = a;
		if (a > WAV_LOUD) {
			/* end the last loud frame's number, from 1. */
			d = frames - end - 1;
			if (loud == 0 || d > rate * WAV_GAP_MAX / 1000)
				start = frames;
			else if (d >= rate * WAV_GAP_MIN / 1000) {
				gaps++;
				gap += d;
			}
			end = frames;
			loud++;
			if (prev < 0 && l >= 0)
				rises++;
		}
		prev = l;
		for (i = 0; i < nt; i++) {
			s0 = l + coeff[i] * s1[i] - s2[i];
			s2[i] = s1[i];
			s1[i] = s0;
		}
		if (frames % win != 0)
			continue;
		for (i = n = 0; i < nt; i++) {
			if (tone_amp(s1[i], s2[i], coeff[i], win) >= WAV_TONE) {
				held[i] += WAV_WIN;
				n++;
			}
			s1[i] = s2[i] = 0;
		}
		if (n == WAV_TONES)
			both += WAV_WIN;
	}
	(void)fclose(f);
	printf("rate %u frames %llu peak %d loud_ms %llu hz %llu gaps %llu "
	    "gap_ms %llu last_ms %llu", rate,
	    (unsigned long long)frames, peak,
	    (unsigned long long)(loud * 1000 / rate),
	    (unsigned long long)(loud > 0 ? rises * rate / loud : 0),
	    (unsigned long long)gaps,
	    (unsigned long long)(gap * 1000 / rate),
	    (unsigned long long)(loud > 0 ? (end - start + 1) * 1000 / rate :
	    0));
	for (i = 0; i < nt; i++)
		printf(" t%d_ms %llu", atoi(argv[i + 2]),
		    (unsigned long long)held[i]);
	if (nt == WAV_TONES)
		printf(" both_ms %llu", (unsigned long long)both);
	printf("\n");
	return (0);
}
