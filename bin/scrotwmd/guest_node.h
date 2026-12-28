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

#ifndef GUEST_NODE_H
#define GUEST_NODE_H

#include <stdint.h>

/* The device nodes of one kind, and the user PID 1 gives them to. */
struct guest_node {
	unsigned int	 major;
	unsigned int	 lo, hi;	/* minors lo to hi - 1 */
	uint32_t	 uid, gid;
};

/*
 * dir's name given to w's user, 0600, when it is a character device of
 * w's major and minors.  It is held by an O_PATH descriptor and changed
 * through it: a name the root's tree could swap between a look and a
 * change is never the one changed.  The mode first: it is never the
 * user's and wider.  0 given; GUEST_NODE_NOT, another file or device,
 * left alone; else -1, *what what was refused and errno why.
 */
#define GUEST_NODE_NOT	1
int	guest_node_give(int dir, const char *name, const struct guest_node *w,
	    const char **what);

#endif /* GUEST_NODE_H */
