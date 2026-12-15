/*
 * Copyright (c) 2026 Marco Peereboom <marco@scrotwmos.org>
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


#include <string.h>

#include "bin/scrotwmd/user_dirs.h"

#define DOWNLOAD_KEY	"XDG_DOWNLOAD_DIR="

/* The line at s (n bytes) sets the download directory. */
static int
download_line(const char *s, size_t n)
{
	while (n > 0 && (*s == ' ' || *s == '\t')) {
		s++;
		n--;
	}
	return (n >= sizeof(DOWNLOAD_KEY) - 1 &&
	    memcmp(s, DOWNLOAD_KEY, sizeof(DOWNLOAD_KEY) - 1) == 0);
}

ssize_t
user_dirs_download(const char *in, size_t inlen, const char *dir,
    char *out, size_t len)
{
	const char	*nl;
	size_t		 o = 0, i = 0, n, dl;

	if (dir == NULL || dir[0] != '/' || strpbrk(dir, "\"\\$\n") != NULL)
		return (-1);
	dl = strlen(dir);
	if (in == NULL)
		inlen = 0;
	while (i < inlen) {
		nl = memchr(in + i, '\n', inlen - i);
		n = nl == NULL ? inlen - i : (size_t)(nl - (in + i)) + 1;
		if (!download_line(in + i, n)) {
			if (o + n + 1 > len)
				return (-1);
			memcpy(out + o, in + i, n);
			o += n;
			if (nl == NULL)
				out[o++] = '\n';
		}
		i += n;
	}
	n = sizeof(DOWNLOAD_KEY) - 1;
	if (o + n + dl + 4 > len)
		return (-1);
	memcpy(out + o, DOWNLOAD_KEY "\"", n + 1);
	o += n + 1;
	memcpy(out + o, dir, dl);
	o += dl;
	memcpy(out + o, "\"\n", 3);
	return ((ssize_t)(o + 2));
}
