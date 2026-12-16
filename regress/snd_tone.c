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
 * snd_tone -- the microphone's tone for check-sound (test_sound_boot.sh):
 * a square wave of hz, s seconds, raw S16_LE 48 kHz stereo, on its
 * standard output.  qemu's capture reads it through ALSA's file plugin,
 * as the onboard card's microphone.  A third of full scale.
 */

#include <err.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define TONE_RATE	48000
#define TONE_AMP	10000

int
main(int argc, char *argv[])
{
	int16_t	f[2];
	long	hz, s, n, k, half;

	if (argc != 3 || (hz = strtol(argv[1], NULL, 10)) < 10 ||
	    hz > TONE_RATE / 4 || (s = strtol(argv[2], NULL, 10)) < 1 ||
	    s > 600)
		errx(1, "usage: snd_tone hz seconds");
	half = TONE_RATE / hz / 2;
	n = s * TONE_RATE;
	for (k = 0; k < n; k++) {
		f[0] = f[1] = (k / half) % 2 == 0 ? TONE_AMP : -TONE_AMP;
		if (fwrite(f, sizeof(f), 1, stdout) != 1)
			err(1, "stdout");
	}
	return (fflush(stdout) == 0 ? 0 : 1);
}
