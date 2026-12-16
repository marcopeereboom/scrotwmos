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
 * virtio_snd -- the sound device (virtio 1.2, id 25) on virtio-pci, a
 * session VM's (-H).  It plays and it records.
 *
 * Two streams: id 0 playback, id 1 capture, each S16_LE, 48 kHz,
 * stereo, and no other format.  No jacks, no channel maps, no controls
 * (VIRTIO_SND_F_CTLS is not offered), so no jack sense reaches the
 * guest.  Four queues: control (0), event (1), tx (2), rx (3).  The
 * event queue is never used: no event is sent.
 *
 * A control request is served on the vcpu that wrote the notify, under
 * the device's lock.  Its fields are checked before any is used: the
 * request's size for its code, the stream id, and SET_PARAMS's format,
 * rate, channels, features and sizes.  A request the device does not
 * do answers NOT_SUPP; a field out of range answers BAD_MSG.
 *
 * A tx message is the xfer header (the stream id), the frames, and the
 * status the device writes: readable bytes, then at least 8 writable
 * bytes, the status in the last writable buffer.  An rx message is the
 * xfer header alone readable, then the frames' buffers and the status's,
 * the last, all writable.  The frames are whole frames.  A message of
 * another shape, or on the other stream's queue, is a lie, and the guest
 * is halted as hostile (vpci_wedge), as the disk's rule is.  Messages
 * are taken in order and kept until they are done.
 *
 * The device's thread plays.  One period (snd_wire.h) at a time goes to
 * the monitor's socket, on a credit; the monitor gives credits at the
 * rate the card plays.  With no socket the thread gives itself one
 * credit each period on the host's clock, and the frames go to nothing.
 * A message is complete when its last frame is in a period: its status
 * is OK and it goes to the used ring.  Short of a period, the frames
 * that are there go with silence after them, so the guest's last
 * message completes.  STOP and RELEASE complete every message held.
 *
 * The thread records on the host's clock, one period each SND_PERIOD_NS
 * while the capture stream runs: the oldest SND_REC period the monitor
 * sent, or silence when there is none.  The monitor sends them only
 * while the microphone is on for this session, so with it off the guest
 * records silence, not an error.  An rx message is complete when its
 * frames are full: its used length the frames' bytes and the status's.
 *
 * Trust boundary: the rings are the guest's.  virtqueue.c bounds every
 * buffer inside guest RAM before a byte is read or written; the device
 * copies the frames under its lock, and only with Bus Master Enable set.
 */

#define _GNU_SOURCE	/* pipe2 */

#include "vmm/virtio_pci.h"
#include "vmm/snd_wire.h"

#include <linux/virtio_snd.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define VSND_ID		25		/* the virtio sound device */
#define VSND_SLOT	31		/* 00:1f.0 */
#define VSND_QUEUE_MAX	64
#define VSND_NSEGS	64		/* a message's buffers, at most */
#define VSND_REQ_MAX	64		/* a control request's bytes, at most */
#define VSND_RESP_MAX	128		/* a control response's, at most */
#define VSND_BUFFER_MAX	(256 * 1024)	/* SET_PARAMS's buffer, at most */
#define VSND_SAID	8		/* refused requests logged */
#define VSND_STREAMS	2

#define VSND_CTL	VIRTIO_SND_VQ_CONTROL
#define VSND_TX		VIRTIO_SND_VQ_TX
#define VSND_RX		VIRTIO_SND_VQ_RX
#define VSND_PLAY	0		/* the streams' ids */
#define VSND_REC	1

#define VSND_IDLE	0		/* a stream's states */
#define VSND_SET	1
#define VSND_PREPARED	2
#define VSND_RUNNING	3

/* A message held: its head, its frames' buffers, its status. */
struct vsnd_msg {
	uint16_t	 head;
	uint32_t	 nseg;
	struct vq_seg	 seg[VSND_NSEGS];	/* the frames' alone */
	uint8_t		*status;		/* 8 writable bytes */
	uint32_t	 len;			/* the frames' bytes */
	uint32_t	 off;			/* played, or recorded */
};

/* A stream: its state, its sizes, its queue, its messages held. */
struct vsnd_stream {
	int		 state;
	uint32_t	 qi;
	uint32_t	 buffer_bytes;
	uint32_t	 period_bytes;
	uint64_t	 tick;		/* the next period on the host's clock */
	struct vsnd_msg	 msg[VSND_QUEUE_MAX];
	uint32_t	 first, n;	/* a ring */
};

static struct {
	struct vpci	 t;
	struct vm	*vm;
	int		 sock;		/* the monitor's, or -1 */
	uint32_t	 credit;
	struct vsnd_stream st[VSND_STREAMS];
	struct vq_seg	 segs[VSND_NSEGS + 2];
	struct snd_play	 play;
	uint8_t		 rec[SND_REC_HELD][SND_PERIOD_BYTES];
	uint32_t	 rec_first, rec_n;	/* the monitor's, a ring */
	pthread_t	 th;
	int		 have_th;
	int		 wake[2];	/* vsnd_stop -> the thread */
	int		 said;		/* refusals logged */
} vs = { .sock = -1, .wake = { -1, -1 },
    .st = { { .qi = VSND_TX }, { .qi = VSND_RX } } };

static uint64_t
now_ns(void)
{
	struct timespec	ts;

	(void)clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec);
}

/* The config space: jacks 0, streams 2, chmaps 0, controls 0. */
static void
config(struct vpci *t, uint64_t off, uint32_t len, uint8_t *data,
    int is_write)
{
	struct virtio_snd_config	c;

	(void)t;
	if (is_write)
		return;
	memset(&c, 0, sizeof(c));
	c.streams = VSND_STREAMS;
	memcpy(data, (uint8_t *)&c + off, len);
}

/* m to its stream's used ring, its status OK, used its length: rv's. */
static int
put(struct vm *vm, struct vsnd_stream *s, struct vsnd_msg *m, uint32_t used)
{
	struct virtio_snd_pcm_status	st;
	int				rv;

	memset(&st, 0, sizeof(st));
	st.status = VIRTIO_SND_S_OK;
	memcpy(m->status, &st, sizeof(st));
	s->first = (s->first + 1) % VSND_QUEUE_MAX;
	s->n--;
	if ((rv = vq_put(vm, &vs.t.q[s->qi], m->head, used)) < 0)
		vpci_wedge(vm, &vs.t, "used ring");
	return (rv);
}

/*
 * Every message s holds to the used ring, done or not: STOP, RELEASE.
 * 1 when the queue's vector is due.
 */
static int
complete_all(struct vm *vm, struct vsnd_stream *s)
{
	int	rv, irq = 0;

	while (s->n > 0) {
		if ((rv = put(vm, s, &s->msg[s->first],
		    sizeof(struct virtio_snd_pcm_status))) < 0)
			return (irq);
		irq |= rv;
	}
	return (irq);
}

/* The state at a reset: no message, the streams idle, nothing recorded. */
static void
reset(struct vpci *t)
{
	int	k;

	(void)t;
	for (k = 0; k < VSND_STREAMS; k++) {
		vs.st[k].first = vs.st[k].n = 0;
		vs.st[k].state = VSND_IDLE;
		vs.st[k].buffer_bytes = vs.st[k].period_bytes = 0;
	}
	vs.rec_first = vs.rec_n = 0;
}

/* SET_PARAMS: the one format, rate and layout, sizes whole periods. */
static uint32_t
set_params(struct vsnd_stream *s, const struct virtio_snd_pcm_set_params *p)
{
	if (s->state == VSND_RUNNING)
		return (VIRTIO_SND_S_BAD_MSG);
	if (p->features != 0 || p->channels != SND_CHANNELS ||
	    p->format != VIRTIO_SND_PCM_FMT_S16 ||
	    p->rate != VIRTIO_SND_PCM_RATE_48000)
		return (VIRTIO_SND_S_NOT_SUPP);
	if (p->period_bytes == 0 || p->period_bytes % SND_FRAME_BYTES != 0 ||
	    p->buffer_bytes < p->period_bytes ||
	    p->buffer_bytes % p->period_bytes != 0 ||
	    p->buffer_bytes > VSND_BUFFER_MAX)
		return (VIRTIO_SND_S_BAD_MSG);
	s->buffer_bytes = p->buffer_bytes;
	s->period_bytes = p->period_bytes;
	s->state = VSND_SET;
	return (VIRTIO_SND_S_OK);
}

/* PCM_INFO: the streams from start_id, count of them, into resp. */
static uint32_t
pcm_info(const struct virtio_snd_query_info *qi, uint8_t *resp, uint32_t cap,
    uint32_t *rlen)
{
	struct virtio_snd_pcm_info	info;
	uint32_t			k;

	if (qi->start_id >= VSND_STREAMS || qi->count == 0 ||
	    qi->count > VSND_STREAMS - qi->start_id ||
	    qi->size != sizeof(info) || cap / sizeof(info) < qi->count)
		return (VIRTIO_SND_S_BAD_MSG);
	for (k = 0; k < qi->count; k++) {
		memset(&info, 0, sizeof(info));
		info.formats = 1ULL << VIRTIO_SND_PCM_FMT_S16;
		info.rates = 1ULL << VIRTIO_SND_PCM_RATE_48000;
		info.direction = qi->start_id + k == VSND_PLAY ?
		    VIRTIO_SND_D_OUTPUT : VIRTIO_SND_D_INPUT;
		info.channels_min = info.channels_max = SND_CHANNELS;
		memcpy(resp + k * sizeof(info), &info, sizeof(info));
	}
	*rlen = qi->count * (uint32_t)sizeof(info);
	return (VIRTIO_SND_S_OK);
}

/*
 * One control request, req its readable bytes (len of them): the status
 * into the response, and *rlen the response's bytes past the header.
 * *irq gets the queues whose vector is due, a bit for each.
 */
static uint32_t
request(struct vm *vm, const uint8_t *req, uint32_t len, uint8_t *resp,
    uint32_t cap, uint32_t *rlen, int *irq)
{
	struct virtio_snd_query_info	qi;
	struct virtio_snd_pcm_set_params sp;
	struct virtio_snd_pcm_hdr	ph;
	struct virtio_snd_hdr		h;
	struct vsnd_stream		*s;

	*rlen = 0;
	if (len < sizeof(h))
		return (VIRTIO_SND_S_BAD_MSG);
	memcpy(&h, req, sizeof(h));
	switch (h.code) {
	case VIRTIO_SND_R_PCM_INFO:
	case VIRTIO_SND_R_JACK_INFO:
	case VIRTIO_SND_R_CHMAP_INFO:
		if (len != sizeof(qi))
			return (VIRTIO_SND_S_BAD_MSG);
		memcpy(&qi, req, sizeof(qi));
		if (h.code != VIRTIO_SND_R_PCM_INFO)
			return (VIRTIO_SND_S_BAD_MSG);	/* none of them */
		return (pcm_info(&qi, resp, cap, rlen));
	case VIRTIO_SND_R_PCM_SET_PARAMS:
		if (len != sizeof(sp))
			return (VIRTIO_SND_S_BAD_MSG);
		memcpy(&sp, req, sizeof(sp));
		if (sp.hdr.stream_id >= VSND_STREAMS)
			return (VIRTIO_SND_S_BAD_MSG);
		return (set_params(&vs.st[sp.hdr.stream_id], &sp));
	case VIRTIO_SND_R_PCM_PREPARE:
	case VIRTIO_SND_R_PCM_RELEASE:
	case VIRTIO_SND_R_PCM_START:
	case VIRTIO_SND_R_PCM_STOP:
		if (len != sizeof(ph))
			return (VIRTIO_SND_S_BAD_MSG);
		memcpy(&ph, req, sizeof(ph));
		if (ph.stream_id >= VSND_STREAMS)
			return (VIRTIO_SND_S_BAD_MSG);
		s = &vs.st[ph.stream_id];
		break;
	default:
		return (VIRTIO_SND_S_NOT_SUPP);
	}
	switch (h.code) {
	case VIRTIO_SND_R_PCM_PREPARE:
		if (s->state == VSND_IDLE || s->state == VSND_RUNNING)
			return (VIRTIO_SND_S_BAD_MSG);
		s->state = VSND_PREPARED;
		return (VIRTIO_SND_S_OK);
	case VIRTIO_SND_R_PCM_START:
		if (s->state != VSND_PREPARED)
			return (VIRTIO_SND_S_BAD_MSG);
		s->state = VSND_RUNNING;
		s->tick = now_ns();
		if (s->qi == VSND_RX) {
			s->tick += SND_PERIOD_NS;
			vs.rec_first = vs.rec_n = 0;
			(void)write(vs.wake[1], "g", 1);  /* its clock on */
		}
		return (VIRTIO_SND_S_OK);
	case VIRTIO_SND_R_PCM_STOP:
		if (s->state != VSND_RUNNING)
			return (VIRTIO_SND_S_BAD_MSG);
		s->state = VSND_PREPARED;
		*irq |= complete_all(vm, s) << s->qi;
		return (VIRTIO_SND_S_OK);
	default:		/* RELEASE: the parameters kept (spec 5.14) */
		if (s->state == VSND_RUNNING)
			return (VIRTIO_SND_S_BAD_MSG);
		s->state = s->state == VSND_IDLE ? VSND_IDLE : VSND_SET;
		*irq |= complete_all(vm, s) << s->qi;
		return (VIRTIO_SND_S_OK);
	}
}

/*
 * The control queue, one ring's worth a pass.  A request is its readable
 * buffers, VSND_REQ_MAX bytes at most; the response its writable ones,
 * the header first, the rest after it.
 */
static void
serve_ctl(struct vm *vm, struct vpci *t)
{
	struct vq		*q = &t->q[VSND_CTL];
	struct virtio_snd_hdr	 h;
	uint8_t			 req[VSND_REQ_MAX], resp[VSND_RESP_MAX];
	uint32_t		 k, n, i, len, wlen, rlen, put, part;
	uint16_t		 head;
	int			 rv, irq = 0, ioq = 0;

	for (k = 0; k < q->num && vq_live(q, t->status) && !vm_stopping();
	    k++) {
		rv = vq_peek(vm, q, &head);
		if (rv < 0)
			vpci_wedge(vm, t, "avail ring");
		if (rv <= 0)
			break;
		if (vq_chain(vm, q, head, vs.segs, VSND_NSEGS + 2, &n) != 0) {
			vpci_wedge(vm, t, "descriptor chain");
			break;
		}
		for (i = 0, len = 0; i < n && !vs.segs[i].write; i++) {
			if (vs.segs[i].len > VSND_REQ_MAX - len) {
				vpci_wedge(vm, t, "control request size");
				goto out;
			}
			memcpy(req + len, vs.segs[i].p, vs.segs[i].len);
			len += vs.segs[i].len;
		}
		for (wlen = 0; i < n && vs.segs[i].write; i++)
			wlen += vs.segs[i].len;
		if (i < n || wlen < sizeof(h)) {
			vpci_wedge(vm, t, "control response");
			break;
		}
		memset(&h, 0, sizeof(h));
		memset(resp, 0, sizeof(resp));
		h.code = request(vm, req, len, resp + sizeof(h),
		    (uint32_t)(sizeof(resp) - sizeof(h)), &rlen, &ioq);
		/* A refusal said, the first VSND_SAID: a guest's is its own. */
		if (h.code != VIRTIO_SND_S_OK && vs.said < VSND_SAID) {
			vs.said++;
			warnx("virtio-snd: request 0x%x: 0x%x",
			    len >= 4 ? (unsigned)*(const uint32_t *)req : 0,
			    h.code);
		}
		rlen += sizeof(h);
		if (rlen > wlen) {	/* no room for the answer */
			h.code = VIRTIO_SND_S_BAD_MSG;
			rlen = (uint32_t)sizeof(h);
		}
		memcpy(resp, &h, sizeof(h));
		for (i = 0, put = 0; i < n && put < rlen; i++) {
			if (!vs.segs[i].write)
				continue;
			part = vs.segs[i].len < rlen - put ? vs.segs[i].len :
			    rlen - put;
			memcpy(vs.segs[i].p, resp + put, part);
			put += part;
		}
		rv = vq_used(vm, q, head, rlen);
		if (rv < 0) {
			vpci_wedge(vm, t, "used ring");
			break;
		}
		irq |= rv;
	}
out:
	if (irq)
		vpci_fire(t, VSND_CTL);
	if (ioq & 1 << VSND_TX)
		vpci_fire(t, VSND_TX);
	if (ioq & 1 << VSND_RX)
		vpci_fire(t, VSND_RX);
}

/*
 * The xfer header's stream id from the first r readable segments, the
 * frames past it into m (tx): 0, or -1 when the header is short.
 */
static int
xfer_hdr(struct vsnd_msg *m, uint32_t r, uint32_t *sid)
{
	struct virtio_snd_pcm_xfer	x;
	uint32_t			i, hdr, skip;

	for (i = 0, hdr = 0; i < r && hdr < sizeof(x); i++) {
		skip = vs.segs[i].len < sizeof(x) - hdr ? vs.segs[i].len :
		    (uint32_t)sizeof(x) - hdr;
		memcpy((uint8_t *)&x + hdr, vs.segs[i].p, skip);
		hdr += skip;
		if (skip < vs.segs[i].len) {
			m->seg[m->nseg].p = vs.segs[i].p + skip;
			m->seg[m->nseg].len = vs.segs[i].len - skip;
			m->len += m->seg[m->nseg++].len;
		}
	}
	for (; i < r; i++) {
		m->seg[m->nseg] = vs.segs[i];
		m->len += m->seg[m->nseg++].len;
	}
	if (hdr < sizeof(x))
		return (-1);
	*sid = x.stream_id;
	return (0);
}

/*
 * The tx or rx queue: each message checked and held, in order, while
 * there is room.  The thread plays them, or records into them.
 */
static void
serve_io(struct vm *vm, struct vpci *t, struct vsnd_stream *s)
{
	struct vq		*q = &t->q[s->qi];
	struct vsnd_msg		*m;
	uint32_t		 n, i, r, w, sid;
	uint16_t		 head;
	int			 rv, took = 0, rx = s->qi == VSND_RX;

	while (s->n < VSND_QUEUE_MAX && vq_live(q, t->status) &&
	    !vm_stopping()) {
		rv = vq_take(vm, q, &head);
		if (rv < 0)
			vpci_wedge(vm, t, "avail ring");
		if (rv <= 0)
			break;
		if (vq_chain(vm, q, head, vs.segs, VSND_NSEGS + 2, &n) != 0) {
			vpci_wedge(vm, t, "descriptor chain");
			break;
		}
		for (r = 0; r < n && !vs.segs[r].write; r++)
			;
		for (w = r; w < n && vs.segs[w].write; w++)
			;
		if (r == 0 || w < n || w == r || (rx && w - r < 2) ||
		    vs.segs[n - 1].len < sizeof(struct virtio_snd_pcm_status)) {
			vpci_wedge(vm, t, rx ? "rx message shape" :
			    "tx message shape");
			break;
		}
		m = &s->msg[(s->first + s->n) % VSND_QUEUE_MAX];
		memset(m, 0, sizeof(*m));
		m->head = head;
		m->status = vs.segs[n - 1].p;
		if (xfer_hdr(m, r, &sid) != 0 || (rx && m->nseg != 0)) {
			vpci_wedge(vm, t, "xfer header");
			break;
		}
		/* An rx message's frames: the writable buffers but the last. */
		for (i = r; rx && i < n - 1; i++) {
			m->seg[m->nseg] = vs.segs[i];
			m->len += m->seg[m->nseg++].len;
		}
		if (sid != (rx ? VSND_REC : VSND_PLAY) ||
		    m->len % SND_FRAME_BYTES != 0) {
			vpci_wedge(vm, t, rx ? "rx message" : "tx message");
			break;
		}
		s->n++;
		took = 1;
	}
	/* The thread plays what came; it waits on the socket otherwise. */
	if (took && !rx)
		(void)write(vs.wake[1], "g", 1);
}

static void
serve(struct vm *vm, struct vpci *t, uint32_t qi)
{
	if (qi == VSND_CTL)
		serve_ctl(vm, t);
	else if (qi == VSND_TX)
		serve_io(vm, t, &vs.st[VSND_PLAY]);
	else if (qi == VSND_RX)
		serve_io(vm, t, &vs.st[VSND_REC]);
	/* Event: buffers posted, never used. */
}

/*
 * One period from the held messages, silence after the last frame; the
 * messages it ends to the used ring.  Under the lock, bus master.  1
 * when the tx queue's vector is due.
 */
static int
take_period(struct vm *vm)
{
	struct vsnd_stream	*s = &vs.st[VSND_PLAY];
	struct vsnd_msg		*m;
	uint32_t		 got = 0, i, at, part;
	int			 rv, irq = 0;

	while (got < SND_PERIOD_BYTES && s->n > 0) {
		m = &s->msg[s->first];
		/* The segment at m->off, and the bytes into it. */
		for (i = 0, at = m->off; i < m->nseg && at >= m->seg[i].len;
		    i++)
			at -= m->seg[i].len;
		if (i < m->nseg) {
			part = m->seg[i].len - at;
			if (part > SND_PERIOD_BYTES - got)
				part = SND_PERIOD_BYTES - got;
			memcpy(vs.play.pcm + got, m->seg[i].p + at, part);
			got += part;
			m->off += part;
		}
		if (m->off < m->len)
			continue;
		if ((rv = put(vm, s, m,
		    sizeof(struct virtio_snd_pcm_status))) < 0)
			break;
		irq |= rv;
	}
	memset(vs.play.pcm + got, 0, SND_PERIOD_BYTES - got);
	return (irq);
}

/*
 * One period into the held rx messages: the monitor's oldest, or silence;
 * the messages it fills to the used ring.  Under the lock, bus master.
 * 1 when the rx queue's vector is due.
 */
static int
give_period(struct vm *vm)
{
	static const uint8_t	 quiet[SND_PERIOD_BYTES];
	struct vsnd_stream	*s = &vs.st[VSND_REC];
	struct vsnd_msg		*m;
	const uint8_t		*src = quiet;
	uint32_t		 got = 0, i, at, part;
	int			 rv, irq = 0;

	if (vs.rec_n > 0) {
		src = vs.rec[vs.rec_first];
		vs.rec_first = (vs.rec_first + 1) % SND_REC_HELD;
		vs.rec_n--;
	}
	while (got < SND_PERIOD_BYTES && s->n > 0) {
		m = &s->msg[s->first];
		for (i = 0, at = m->off; i < m->nseg && at >= m->seg[i].len;
		    i++)
			at -= m->seg[i].len;
		if (i < m->nseg) {
			part = m->seg[i].len - at;
			if (part > SND_PERIOD_BYTES - got)
				part = SND_PERIOD_BYTES - got;
			memcpy(m->seg[i].p + at, src + got, part);
			got += part;
			m->off += part;
		}
		if (m->off < m->len)
			continue;
		if ((rv = put(vm, s, m, m->len +
		    (uint32_t)sizeof(struct virtio_snd_pcm_status))) < 0)
			break;
		irq |= rv;
	}
	return (irq);
}

/* The socket ended: the monitor's hang-up, a bad record, a short write. */
static void
sock_end(void)
{
	(void)close(vs.sock);
	vs.sock = -1;
	vs.credit = 0;
	vs.st[VSND_PLAY].tick = now_ns();
	vs.rec_first = vs.rec_n = 0;
}

/*
 * One record, the socket readable: a credit, or a period of the
 * microphone, held while the capture stream runs.  The monitor's hang-up
 * or a bad record ends the socket.
 */
static void
read_record(void)
{
	static struct snd_play	r;
	struct snd_credit	c;
	ssize_t			n;
	uint32_t		k;

	if ((n = read(vs.sock, &r, sizeof(r))) < 0 && errno == EINTR)
		return;
	if (n == (ssize_t)sizeof(c)) {
		memcpy(&c, &r, sizeof(c));
		if (c.op == SND_CREDIT && c.n >= 1 && c.n <= SND_WINDOW) {
			vs.credit += c.n;
			if (vs.credit > SND_WINDOW)
				vs.credit = SND_WINDOW;
			return;
		}
	} else if (n == (ssize_t)sizeof(r) && r.op == SND_REC &&
	    r.frames == SND_PERIOD_FRAMES) {
		if (vs.st[VSND_REC].state != VSND_RUNNING)
			return;
		if (vs.rec_n == SND_REC_HELD) {
			vs.rec_first = (vs.rec_first + 1) % SND_REC_HELD;
			vs.rec_n--;
		}
		k = (vs.rec_first + vs.rec_n++) % SND_REC_HELD;
		memcpy(vs.rec[k], r.pcm, SND_PERIOD_BYTES);
		return;
	}
	sock_end();
}

/* The ms to the nearer of the streams' host-clock periods, or -1. */
static int
timeout(void)
{
	struct vsnd_stream	*p = &vs.st[VSND_PLAY], *c = &vs.st[VSND_REC];
	uint64_t		 t = now_ns(), at = 0;

	if (p->state == VSND_RUNNING && vs.sock < 0)
		at = p->tick;
	if (c->state == VSND_RUNNING && (at == 0 || c->tick < at))
		at = c->tick;
	if (at == 0)
		return (-1);
	return (at > t ? (int)((at - t) / 1000000) : 0);
}

/*
 * The thread: credits in, periods out, until vsnd_stop wakes it; and
 * the capture filled on the host's clock.  A 'g' on the wake pipe is
 * new messages or a new socket, taken at once.
 */
static void *
player(void *arg)
{
	struct vsnd_stream	*p = &vs.st[VSND_PLAY], *c = &vs.st[VSND_REC];
	struct pollfd		 pf[2];
	uint64_t		 t;
	int			 irq, rirq, to;
	char			 b[64];

	(void)arg;
	for (;;) {
		(void)pthread_mutex_lock(&vs.t.mtx);
		to = timeout();
		pf[0].fd = vs.wake[0];
		pf[1].fd = vs.sock;
		(void)pthread_mutex_unlock(&vs.t.mtx);
		pf[0].events = pf[1].events = POLLIN;
		pf[0].revents = pf[1].revents = 0;
		memset(b, 0, sizeof(b));
		if (poll(pf, 2, to) < 0 && errno != EINTR)
			break;
		if (pf[0].revents != 0 && (read(vs.wake[0], b,
		    sizeof(b)) <= 0 || memchr(b, 's', sizeof(b)) != NULL))
			break;
		(void)pthread_mutex_lock(&vs.t.mtx);
		if (vs.sock >= 0 && pf[1].revents != 0)
			read_record();
		t = now_ns();
		if (vs.sock < 0) {
			while (p->tick <= t && vs.credit < SND_WINDOW) {
				vs.credit++;
				p->tick += SND_PERIOD_NS;
			}
			if (p->tick <= t)
				p->tick = t + SND_PERIOD_NS;
		}
		irq = rirq = 0;
		while (p->state == VSND_RUNNING && p->n > 0 &&
		    vs.credit > 0 && pci_master(vs.t.fn) &&
		    vq_live(&vs.t.q[VSND_TX], vs.t.status)) {
			irq |= take_period(vs.vm);
			vs.credit--;
			if (vs.sock >= 0 && write(vs.sock, &vs.play,
			    sizeof(vs.play)) != (ssize_t)sizeof(vs.play))
				sock_end();
		}
		/* A period each SND_PERIOD_NS; a late thread does not catch up. */
		if (c->state == VSND_RUNNING && c->tick <= t) {
			if (pci_master(vs.t.fn) &&
			    vq_live(&vs.t.q[VSND_RX], vs.t.status))
				rirq = give_period(vs.vm);
			c->tick += SND_PERIOD_NS;
			if (c->tick <= t)
				c->tick = t + SND_PERIOD_NS;
		}
		if (irq)
			vpci_fire(&vs.t, VSND_TX);
		if (rirq)
			vpci_fire(&vs.t, VSND_RX);
		(void)pthread_mutex_unlock(&vs.t.mtx);
	}
	return (NULL);
}

/*
 * The monitor's end of the sound socket, from the hot-plug slot's thread:
 * the monitor made it, a SOCK_SEQPACKET.  The thread reads it only when
 * poll says a record is there, and writes at most SND_WINDOW periods
 * the monitor has not taken, so neither blocks for long.
 */
int
vsnd_give(int fd)
{
	if (!vs.have_th)
		return (ENODEV);
	(void)pthread_mutex_lock(&vs.t.mtx);
	if (vs.sock >= 0)
		(void)close(vs.sock);
	vs.sock = fd;
	vs.credit = SND_WINDOW;
	vs.rec_first = vs.rec_n = 0;
	(void)pthread_mutex_unlock(&vs.t.mtx);
	(void)write(vs.wake[1], "g", 1);
	warnx("virtio-snd: the monitor's socket taken");
	return (0);
}

int
vsnd_start(struct vm *vm)
{
	int	rv;

	vs.vm = vm;
	vs.play.op = SND_PLAY;
	vs.play.frames = SND_PERIOD_FRAMES;
	vs.t.name = "virtio-snd";
	vs.t.slot = VSND_SLOT;
	vs.t.id = VSND_ID;
	vs.t.queue_max = VSND_QUEUE_MAX;
	vs.t.nq = VIRTIO_SND_VQ_MAX;
	vs.t.serve = serve;
	vs.t.cfg_len = sizeof(struct virtio_snd_config);
	vs.t.config = config;
	vs.t.reset = reset;
	if (pipe2(vs.wake, O_CLOEXEC | O_NONBLOCK) != 0) {
		warn("virtio-snd: the wake pipe");
		return (-1);
	}
	if (vpci_add(vm, &vs.t) != 0)
		return (-1);
	if ((rv = vm_io_thread(&vs.th, player, NULL)) != 0) {
		warnx("virtio-snd: the thread: %s", strerror(rv));
		return (-1);
	}
	vs.have_th = 1;
	return (0);
}

void
vsnd_stop(void)
{
	int	k;

	if (vs.have_th) {
		(void)write(vs.wake[1], "s", 1);
		(void)pthread_join(vs.th, NULL);
		vs.have_th = 0;
	}
	for (k = 0; k < 2; k++)
		if (vs.wake[k] >= 0) {
			(void)close(vs.wake[k]);
			vs.wake[k] = -1;
		}
	if (vs.sock >= 0) {
		(void)close(vs.sock);
		vs.sock = -1;
	}
}
