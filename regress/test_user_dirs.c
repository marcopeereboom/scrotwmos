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


/*
 * A disposable's user-dirs.dirs (bin/scrotwmd/user_dirs.c): its download
 * directory the one save_out reads, every other line kept.
 */

#include "bin/scrotwmd/user_dirs.h"
#include "tally.h"

#include <string.h>

#define D	"XDG_DOWNLOAD_DIR=\"/tmp/open\"\n"

int
main(void)
{
	static const struct {
		const char	*in;
		const char	*want;
		const char	*what;
	} t[] = {
		{ "", D, "no file: the line alone" },
		{ "XDG_DESKTOP_DIR=\"$HOME/Desktop\"\n"
		    "XDG_DOWNLOAD_DIR=\"$HOME/Downloads\"\n"
		    "XDG_MUSIC_DIR=\"$HOME/Music\"\n",
		    "XDG_DESKTOP_DIR=\"$HOME/Desktop\"\n"
		    "XDG_MUSIC_DIR=\"$HOME/Music\"\n" D,
		    "the old download line out, the others kept" },
		{ "# a comment\n  XDG_DOWNLOAD_DIR=\"/x\"\n",
		    "# a comment\n" D, "an indented one out too" },
		{ "XDG_DOWNLOAD_DIR=\"/a\"\nXDG_DOWNLOAD_DIR=\"/b\"\n", D,
		    "every one out" },
		{ "XDG_DOWNLOAD_DIRS=\"/x\"", "XDG_DOWNLOAD_DIRS=\"/x\"\n" D,
		    "another key kept, its line ended" },
	};
	char	 buf[256];
	size_t	 i;
	ssize_t	 n;

	tally_plan(sizeof(t) / sizeof(t[0]) + 4);
	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		n = user_dirs_download(t[i].in, strlen(t[i].in), "/tmp/open",
		    buf, sizeof(buf));
		tally_check(n == (ssize_t)strlen(t[i].want) &&
		    strcmp(buf, t[i].want) == 0, "%s", t[i].what);
	}
	n = user_dirs_download(NULL, 0, "/tmp/open", buf, sizeof(buf));
	tally_check(n == (ssize_t)strlen(D) && strcmp(buf, D) == 0,
	    "no file at all: the line alone");
	tally_check(user_dirs_download("", 0, "tmp/open", buf,
	    sizeof(buf)) == -1, "a relative directory: refused");
	tally_check(user_dirs_download("", 0, "/tmp/\"x", buf,
	    sizeof(buf)) == -1 && user_dirs_download("", 0, "/tmp/$x", buf,
	    sizeof(buf)) == -1, "a quote or a dollar in it: refused");
	tally_check(user_dirs_download("", 0, "/tmp/open", buf,
	    strlen(D)) == -1 && user_dirs_download("", 0, "/tmp/open", buf,
	    strlen(D) + 1) == (ssize_t)strlen(D),
	    "one byte short: refused; just room: written");
	return (tally_done());
}
