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

#ifndef BUS_CHAN_H
#define BUS_CHAN_H

#include <stddef.h>
#include <stdint.h>

#include "lib/libbus/bus_msg.h"

/*
 * A session's control channel (CTL_CHAN_*, bus_msg.h): the bytes of a
 * local stream socket, fd, moved over the bus to the other end and
 * back, each way at most BUS_SPAWN_WINDOW not yet taken.  scrotwmd's
 * end is scrotwmctl's connection; the compositor's is its end of a
 * socket pair whose other end is a control client.  The pump is the
 * same at both: each end watches fd as bus_chan_wants says and calls
 * the rest.
 *
 * The stream is whole or gone, never half: fd read to its end (its
 * peer closed it, or shut it for writes) ends the channel, the bytes
 * read sent first; a CLOSE from the peer ends it, the peer's bytes
 * written to fd as far as fd takes them first.  scrotwmctl closes its
 * connection only when it is done with it.
 */
struct bus_chan {
	uint64_t	 id;
	int		 fd;
	uint8_t		 out[BUS_SPAWN_WINDOW];	/* the peer's bytes for fd */
	size_t		 out_len;
	uint64_t	 unacked;	/* fd's bytes sent, not yet taken */
	uint64_t	 taken_owed;	/* written to fd, not yet told */
	int		 eof;		/* fd read to its end */
	/* A chunk read from fd that the bus had no room for: sent first. */
	struct bus_msg	 held;
	int		 has_held;
};

/* What fd waits for: BUS_CHAN_READ, BUS_CHAN_WRITE, or both. */
#define BUS_CHAN_READ	0x01
#define BUS_CHAN_WRITE	0x02

/*
 * How an end sends a message to its peer: 0 sent, 1 not now (the bus is
 * full: the pump stops until bus_chan_pump is called again), -1 the bus
 * is gone.
 */
typedef int	(*bus_chan_send_fn)(void *arg, const struct bus_msg *msg);

/* c made the channel id over fd, nothing in flight. */
void		bus_chan_init(struct bus_chan *c, uint64_t id, int fd);
/*
 * Moves what can move: fd's bytes as CTL_CHAN_DATA while the peer has
 * room, the peer's bytes to fd, CTL_CHAN_TAKEN for what fd took.  0, or
 * -1: the channel ends (fd at its end, its bytes sent; fd broken; the
 * bus gone); the caller sends CLOSE (bus_chan_close) if the bus is up,
 * and closes fd.
 */
int		bus_chan_pump(struct bus_chan *c, bus_chan_send_fn send,
		    void *arg);
/*
 * The peer's message for c: DATA queued for fd, TAKEN its room given
 * back, 0; CLOSE, the peer's bytes written to fd as far as it takes
 * them, 1: the channel ends, no CLOSE owed; -1, a message that lies
 * (past the window, more taken than sent): the channel ends.
 */
int		bus_chan_recv(struct bus_chan *c, const struct bus_msg *msg);
/* What c's fd waits for now (BUS_CHAN_READ, BUS_CHAN_WRITE). */
uint32_t	bus_chan_wants(const struct bus_chan *c);
/* The channel id of a CTL_CHAN_* message msg. */
uint64_t	bus_chan_msg_id(const struct bus_msg *msg);
/* msg made the CLOSE (or, with open, the OPEN) of channel id. */
void		bus_chan_msg(struct bus_msg *msg, uint64_t id, int open);

#endif /* BUS_CHAN_H */
