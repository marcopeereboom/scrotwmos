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

#ifndef SWM_CONSOLE_LINK_H
#define SWM_CONSOLE_LINK_H

/*
 * The way to the page: which frames it has not painted yet, and how many
 * more may go.  A frame is out from its send to the page's answer, its
 * paint.  Times are in microseconds, of one clock that the caller reads.
 */

#include <stdbool.h>
#include <stdint.h>

#define MAX_OUT		64		/* frames sent and not painted */
#define MIN_WINDOW	16384		/* bytes out, whatever the rate */
#define STALL_US	100000		/* a paint this late: the page is busy */

/* A frame out: its size, and what the page had painted at its send. */
struct sent {
	uint64_t	us;
	uint64_t	bytes;
	uint64_t	done;		/* done_bytes then */
	uint64_t	done_us;
	bool		full;		/* the window was full since */
	bool		alone;		/* nothing else was out */
};

struct link {
	uint32_t	seq, acked;	/* the last frame sent, and painted */
	uint32_t	change;		/* the last that is no refresh */
	uint64_t	still_us;	/* its paint */
	uint64_t	out_bytes;	/* sent and not painted */
	uint64_t	done_bytes, done_us;	/* painted; when */
	uint64_t	rate, rate_us;	/* bytes a second, 0: not known; when */
	uint64_t	trip, trip_us;	/* the round trip; when */
	struct sent	sent[MAX_OUT];
};

/* A new page: it owes no paint, and its link is not known. */
void		link_reset(struct link *);
/* Whether the link takes another frame now. */
bool		link_open(struct link *, uint64_t);
/* Whether it takes the next frame and one after it. */
bool		link_wide(const struct link *, uint64_t);
/* A frame of bytes goes out as the next seq. */
void		link_sent(struct link *, uint64_t, uint64_t, bool refresh);
/* The page painted the frames up to n; false when n is not out. */
bool		link_painted(struct link *, uint64_t, uint32_t n);
/* How long the page has shown the last change; 0 while one is out. */
uint64_t	link_quiet(const struct link *, uint64_t);
/* Count the quiet from now. */
void		link_wait(struct link *, uint64_t);
/* The time the link needs for bytes; 0 when its rate is not known. */
uint64_t	link_us(const struct link *, uint64_t);

#endif /* SWM_CONSOLE_LINK_H */
