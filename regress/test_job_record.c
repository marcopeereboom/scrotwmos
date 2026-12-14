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
 * test_job_record -- the job record's writer (lib/libsession/job_record.c)
 * by path and by a descriptor another opened, as the appliance's monitor
 * opens its world's record and sends it:
 *
 *   by path: made 0600, its open entry, an entry, read back whole
 *   by a descriptor: a regular file opened for appending, its entries
 *     after the first run's, both runs read back in one chain
 *   refused: a descriptor not opened for appending, a pipe; each closed
 */

#define _GNU_SOURCE
#include <sys/stat.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lib/libsession/job_record.h"
#include "tally.h"

static char	dir[] = "/tmp/test_job_record.XXXXXX";

/* The entries of path read back in one chain: their count, -1 a break. */
static int
count(const char *path, const char *kind)
{
	struct jrec_reader	r;
	struct jrec_entry	e;
	int			n = 0, rv;

	memset(&r, 0, sizeof(r));
	if ((r.fp = fopen(path, "r")) == NULL)
		return (-1);
	while ((rv = jrec_read(&r, &e)) == 1)
		if (strcmp(e.kind, kind) == 0)
			n++;
	jrec_reader_free(&r);
	return (rv == 0 ? n : -1);
}

/* Whether fd is closed. */
static int
closed(int fd)
{
	return (fcntl(fd, F_GETFD) == -1 && errno == EBADF);
}

int
main(void)
{
	struct jrec	r;
	struct stat	st;
	char		path[64];
	int		fd, p[2];

	tally_plan(5);
	if (mkdtemp(dir) == NULL)
		err(1, "mkdtemp");
	(void)snprintf(path, sizeof(path), "%s/record", dir);

	tally_check(jrec_open(&r, path, "test") == 0 &&
	    stat(path, &st) == 0 && (st.st_mode & 0777) == 0600 &&
	    jrec_put(&r, 1, JREC_WORDS, "a", 1) == 0 &&
	    count(path, JREC_WORDS) == 1,
	    "by path: made 0600, an entry, read back");
	(void)close(r.fd);

	fd = open(path, O_RDWR | O_APPEND | O_CLOEXEC);
	tally_check(fd >= 0 && jrec_take(&r, fd, "test") == 0 &&
	    jrec_put(&r, 2, JREC_WORDS, "b", 1) == 0 &&
	    count(path, JREC_WORDS) == 2 && count(path, JREC_OPEN) == 2,
	    "by a descriptor: its run after the first, one chain");
	(void)close(r.fd);

	fd = open(path, O_RDWR | O_CLOEXEC);
	tally_check(fd >= 0 && jrec_take(&r, fd, "test") == -1 &&
	    errno == EINVAL && r.fd == -1 && closed(fd),
	    "refused: a descriptor not opened for appending, closed");

	tally_check(pipe(p) == 0 && jrec_take(&r, p[1], "test") == -1 &&
	    errno == EINVAL && closed(p[1]),
	    "refused: a pipe, closed");
	(void)close(p[0]);

	tally_check(count(path, JREC_WORDS) == 2,
	    "the record untouched by the refused");

	(void)unlink(path);
	(void)rmdir(dir);
	return (tally_done());
}
