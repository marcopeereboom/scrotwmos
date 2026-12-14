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

/* mon_scratch.c -- a scratch VM given a ready card: see mon_scratch.h. */

#include "lib/libsession/mon_scratch.h"

void
mon_scratch_init(struct mon_scratch *s)
{
	s->pid = -1;
	s->killed = 0;
	s->at = 0;
}

int
mon_scratch_start(struct mon_scratch *s, pid_t pid, uint64_t now)
{
	s->pid = pid;
	s->killed = 0;
	s->at = now;
	return (pid == -1 ? -1 : 0);
}

int
mon_scratch_due(struct mon_scratch *s, uint64_t now, uint64_t limit,
    int *wait)
{
	*wait = 1000;
	if (s->pid == -1 || s->killed)
		return (0);
	if (now - s->at < limit) {
		if (limit - (now - s->at) < 1000)
			*wait = (int)(limit - (now - s->at));
		return (0);
	}
	return (1);
}

int
mon_scratch_reaped(struct mon_scratch *s, pid_t pid, int *killed)
{
	if (pid <= 0 || pid != s->pid)
		return (0);
	*killed = s->killed;
	s->pid = -1;
	return (1);
}
