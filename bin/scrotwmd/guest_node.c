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

/* A device node of PID 1's devtmpfs given to the user (guest_node.h). */

#include "bin/scrotwmd/guest_node.h"

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

int
guest_node_give(int dir, const char *name, const struct guest_node *w,
    const char **what)
{
	struct stat	st;
	int		fd, err = 0, rv = -1;

	*what = "left alone";
	/* A link is opened as itself, and refused below. */
	if ((fd = openat(dir, name, O_PATH | O_NOFOLLOW | O_CLOEXEC)) == -1)
		return (-1);
	if (fstat(fd, &st) != 0)
		err = errno;
	else if (!S_ISCHR(st.st_mode) || major(st.st_rdev) != w->major ||
	    minor(st.st_rdev) < w->lo || minor(st.st_rdev) >= w->hi)
		rv = GUEST_NODE_NOT;
	else if (syscall(SYS_fchmodat2, fd, "", 0600, AT_EMPTY_PATH) != 0 ||
	    fchownat(fd, "", (uid_t)w->uid, (gid_t)w->gid,
	    AT_EMPTY_PATH) != 0) {
		err = errno;
		*what = "not given";
	} else
		rv = 0;
	(void)close(fd);
	errno = err;
	return (rv);
}
