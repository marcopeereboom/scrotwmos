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

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "lib/libbus/bus_chan.h"

void
bus_chan_init(struct bus_chan *c, uint64_t id, int fd)
{
	memset(c, 0, sizeof(*c));
	c->id = id;
	c->fd = fd;
}

/* The peer's bytes to fd, as far as fd takes them: 0, or -1 fd broken. */
static int
chan_write(struct bus_chan *c)
{
	ssize_t	n;

	while (c->out_len > 0) {
		if ((n = write(c->fd, c->out, c->out_len)) < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK ||
			    errno == EINTR)
				break;
			return (-1);
		}
		memmove(c->out, c->out + n, c->out_len - (size_t)n);
		c->out_len -= (size_t)n;
		c->taken_owed += (uint64_t)n;
	}
	return (0);
}

/* What fd took, told: 0, 1 not now, -1 gone. */
static int
chan_tell_taken(struct bus_chan *c, bus_chan_send_fn send, void *arg)
{
	struct bus_msg	msg;
	int		rv;

	if (c->taken_owed == 0)
		return (0);
	memset(&msg, 0, sizeof(msg));
	msg.hdr.type = BUS_MSG_CTL_CHAN_TAKEN;
	msg.hdr.len = sizeof(msg.u.ctl_chan_taken);
	msg.u.ctl_chan_taken.id = c->id;
	msg.u.ctl_chan_taken.n = c->taken_owed;
	if ((rv = send(arg, &msg)) == 0)
		c->taken_owed = 0;
	return (rv);
}

int
bus_chan_pump(struct bus_chan *c, bus_chan_send_fn send, void *arg)
{
	struct bus_msg	msg;
	ssize_t		n;
	int		rv;

	if (chan_write(c) != 0 || (rv = chan_tell_taken(c, send, arg)) < 0)
		return (-1);
	if (rv == 1)
		return (0);
	if (c->has_held) {
		if ((rv = send(arg, &c->held)) < 0)
			return (-1);
		if (rv == 1)
			return (0);
		c->unacked += c->held.u.ctl_chan_data.n;
		c->has_held = 0;
	}
	/* fd's bytes to the peer, while its window has room. */
	while (!c->eof && c->unacked + BUS_SPAWN_CHUNK <= BUS_SPAWN_WINDOW) {
		memset(&msg, 0, sizeof(msg));
		msg.hdr.type = BUS_MSG_CTL_CHAN_DATA;
		msg.hdr.len = sizeof(msg.u.ctl_chan_data);
		msg.u.ctl_chan_data.id = c->id;
		if ((n = read(c->fd, msg.u.ctl_chan_data.data,
		    sizeof(msg.u.ctl_chan_data.data))) < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK ||
			    errno == EINTR)
				break;
			return (-1);
		}
		if (n == 0) {
			c->eof = 1;
			break;
		}
		msg.u.ctl_chan_data.n = (uint64_t)n;
		/* A bus too full for it: held, and sent first next time. */
		if ((rv = send(arg, &msg)) == 1) {
			c->held = msg;
			c->has_held = 1;
			return (0);
		}
		if (rv < 0)
			return (-1);
		c->unacked += (uint64_t)n;
	}
	/* fd at its end, what it gave sent: the stream is over. */
	return (c->eof && !c->has_held ? -1 : 0);
}

int
bus_chan_recv(struct bus_chan *c, const struct bus_msg *msg)
{
	const struct bus_spawn_data	*d = &msg->u.ctl_chan_data;
	const struct bus_spawn_taken	*t = &msg->u.ctl_chan_taken;

	switch (msg->hdr.type) {
	case BUS_MSG_CTL_CHAN_DATA:
		if (bus_msg_validate_ctl_chan_data(d) != 0 ||
		    d->n > sizeof(c->out) - c->out_len)
			return (-1);
		memcpy(c->out + c->out_len, d->data, d->n);
		c->out_len += d->n;
		return (0);
	case BUS_MSG_CTL_CHAN_TAKEN:
		if (bus_msg_validate_spawn_taken(t) != 0 || t->n > c->unacked)
			return (-1);
		c->unacked -= t->n;
		return (0);
	case BUS_MSG_CTL_CHAN_CLOSE:
		(void)chan_write(c);
		return (1);
	default:
		return (-1);
	}
}

uint32_t
bus_chan_wants(const struct bus_chan *c)
{
	uint32_t	w = 0;

	if (!c->eof && !c->has_held &&
	    c->unacked + BUS_SPAWN_CHUNK <= BUS_SPAWN_WINDOW)
		w |= BUS_CHAN_READ;
	if (c->out_len > 0)
		w |= BUS_CHAN_WRITE;
	return (w);
}

uint64_t
bus_chan_msg_id(const struct bus_msg *msg)
{
	switch (msg->hdr.type) {
	case BUS_MSG_CTL_CHAN_DATA:
		return (msg->u.ctl_chan_data.id);
	case BUS_MSG_CTL_CHAN_TAKEN:
		return (msg->u.ctl_chan_taken.id);
	default:
		return (msg->u.ctl_chan.id);
	}
}

void
bus_chan_msg(struct bus_msg *msg, uint64_t id, int open)
{
	memset(msg, 0, sizeof(*msg));
	msg->hdr.type = open ? BUS_MSG_CTL_CHAN_OPEN : BUS_MSG_CTL_CHAN_CLOSE;
	msg->hdr.len = sizeof(msg->u.ctl_chan);
	msg->u.ctl_chan.id = id;
}
