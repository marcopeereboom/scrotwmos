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
 * test_vsnd -- the sound device on virtio-pci, without KVM.  The test
 * plays Linux's virtio-snd driver through pci_mmio, as test_vrng plays
 * the entropy device's, and the monitor's mixer on the other end of a
 * socketpair.  A fake KVM records the irqfds.
 *
 * The function: 1af4:1059, four queues, the device configuration (two
 * streams, no jacks, no channel maps).  The control queue: PCM_INFO says
 * S16, 48 kHz, stereo, output then input; a third stream, or a response
 * with no room, BAD_MSG; JACK_INFO and CHMAP_INFO are BAD_MSG; an
 * unknown code NOT_SUPP; SET_PARAMS of another rate NOT_SUPP, of a
 * buffer not whole periods BAD_MSG; START before PREPARE BAD_MSG.  The
 * play: the frames come out on the socket as periods, in order, one a
 * credit, the window SND_WINDOW; each message complete with status OK
 * once its last frame is out; a short tail padded with silence.  STOP
 * completes what is held.  No socket: the device plays to nothing on the
 * host's clock and the messages still complete.  A reset drops what is
 * held.  The record: with no microphone, the capture's messages fill
 * with silence on the host's clock, each used for its frames and its
 * status; the monitor's SND_REC periods fill them in order.  Hostile: a
 * tx message with no status, one for stream 1, one of a part frame; an
 * rx message for stream 0, and one with frames the device would read,
 * halt the guest.
 */

#define _GNU_SOURCE

#include "vmm/virtio_pci.h"
#include "vmm/snd_wire.h"
#include "tally.h"

#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>

#include <linux/pci_regs.h>
#include <linux/virtio_pci.h>
#include <linux/virtio_snd.h>

#include <err.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define RAM_SIZE	(16ULL << 20)
#define WATCHDOG_S	60
#define QNUM		64
#define SLOT		31
#define NQ		4

/* Queue q's rings in a page of their own; buffers above. */
#define Q_DESC(q)	(0x10000ULL + (uint64_t)(q) * 0x1000)
#define Q_AVAIL(q)	(Q_DESC(q) + 0x800)
#define Q_USED(q)	(Q_DESC(q) + 0xc00)
#define REQ		0x20000ULL	/* a control request */
#define RESP		0x21000ULL	/* its response */
#define XFER		0x22000ULL	/* tx headers, 16 bytes apart */
#define STAT		0x23000ULL	/* tx statuses, 16 bytes apart */
#define PCM		0x30000ULL	/* frames, a message's 0x1000 apart */

#define CTL		0
#define TX		2
#define RX		3
#define RXPCM		0x50000ULL	/* rx frames, a message's 0x1000 apart */
#define RXSTAT		0x24000ULL	/* rx statuses, 16 bytes apart */

#define STATUS_LIVE	(VIRTIO_S_ACKNOWLEDGE | VIRTIO_S_DRIVER | \
			    VIRTIO_S_FEATURES_OK | VIRTIO_S_DRIVER_OK)
#define GOOD_LO(v)	(0xfee00000U | (uint32_t)(v) << 12)
#define GOOD_DATA(v)	(0x30U + (uint32_t)(v))
#define WAIT_MS		2000

int	vmm_halt;

int	vsnd_start(struct vm *vm, int fd);
void	vsnd_stop(void);

static struct vm	vm;
static uint32_t		resp_len = 4 + 64;	/* ctl's response */
static uint16_t		avail_idx[NQ];
static uint16_t		next_desc[NQ];
static uint64_t		bar0, bar2;

static int	halts, halt_why;
static int	mon;		/* the monitor's end of the socket */

void
vm_halt(struct vm *v, int why)
{
	(void)v;
	halts++;
	halt_why = why;
}

int
vm_stopping(void)
{
	return (0);
}

static struct {
	int			nirqfd;
	struct kvm_irqfd	irqfd[VPCI_NVEC];
} kvm;

int
ioctl(int fd, unsigned long req, ...)
{
	va_list	 ap;
	void	*arg;

	va_start(ap, req);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (_IOC_TYPE(req) != KVMIO)
		return ((int)syscall(SYS_ioctl, fd, req, arg));
	switch (req) {
	case KVM_CHECK_EXTENSION:
		return (1);
	case KVM_IRQFD:
		if (kvm.nirqfd < VPCI_NVEC)
			memcpy(&kvm.irqfd[kvm.nirqfd++], arg,
			    sizeof(kvm.irqfd[0]));
		return (0);
	case KVM_SET_GSI_ROUTING:
		return (0);
	}
	errno = ENOTTY;
	return (-1);
}

/* --- the guest's accesses --- */

static uint64_t
ecam(uint32_t reg)
{
	return (PCI_ECAM_BASE | (uint64_t)SLOT << 15 | reg);
}

static uint32_t
cfg_rd(uint32_t reg, uint32_t len)
{
	uint8_t		data[4];
	uint32_t	v = 0;

	if (pci_mmio(&vm, ecam(reg), len, data, 0) != 1)
		errx(1, "config read 0x%x not the bus's", reg);
	memcpy(&v, data, len);
	return (v);
}

static void
cfg_wr(uint32_t reg, uint32_t len, uint32_t v)
{
	uint8_t	data[4];

	memcpy(data, &v, sizeof(data));
	if (pci_mmio(&vm, ecam(reg), len, data, 1) != 1)
		errx(1, "config write 0x%x not the bus's", reg);
}

static uint32_t
mm_rd(uint64_t addr, uint32_t len)
{
	uint8_t		data[8];
	uint32_t	v = 0;

	memset(data, 0x77, sizeof(data));
	if (pci_mmio(&vm, addr, len, data, 0) != 1)
		errx(1, "read 0x%llx not the bus's", (unsigned long long)addr);
	memcpy(&v, data, len > 4 ? 4 : len);
	return (v);
}

static void
mm_wr(uint64_t addr, uint32_t len, uint32_t v)
{
	uint8_t	data[8];

	memset(data, 0, sizeof(data));
	memcpy(data, &v, sizeof(v));
	if (pci_mmio(&vm, addr, len, data, 1) != 1)
		errx(1, "write 0x%llx not the bus's", (unsigned long long)addr);
}

static void
com_wr(uint64_t off, uint32_t len, uint32_t v)
{
	mm_wr(bar0 + VPCI_COMMON + off, len, v);
}

static uint32_t
com_rd(uint64_t off, uint32_t len)
{
	return (mm_rd(bar0 + VPCI_COMMON + off, len));
}

#include "guest_mem.h"

static void
desc_set(int q, uint16_t i, uint64_t addr, uint32_t len, uint16_t flags,
    uint16_t next)
{
	struct vring_desc	d;

	d.addr = addr;
	d.len = len;
	d.flags = flags;
	d.next = next;
	memcpy(gpa(Q_DESC(q) + VRING_DESC_SIZE(i)), &d, sizeof(d));
}

static void
push(int q, uint16_t head)
{
	st16(Q_AVAIL(q) + VRING_AVAIL_RING(avail_idx[q] % QNUM), head);
	avail_idx[q]++;
	st16(Q_AVAIL(q) + VRING_AVAIL_IDX, avail_idx[q]);
	mm_wr(bar0 + VPCI_NOTIFY + (uint64_t)q * VPCI_NOTIFY_MULT, 2,
	    (uint32_t)q);
}

static uint16_t
used_idx(int q)
{
	return (ld16(Q_USED(q) + VRING_USED_IDX));
}

/* Queue q's used index at n, in WAIT_MS: 1, or 0. */
static int
used_q(int q, uint16_t n)
{
	int64_t		end = now_ms() + WAIT_MS;
	struct timespec	ts = { 0, 1000000 };

	while ((int16_t)(used_idx(q) - n) < 0) {
		if (now_ms() > end)
			return (0);
		(void)nanosleep(&ts, NULL);
	}
	return (1);
}

/* The tx queue's used index at n, in WAIT_MS: 1, or 0. */
static int
used_at(uint16_t n)
{
	return (used_q(TX, n));
}

/* The length of the rx queue's used entry n. */
static uint32_t
rx_used_len(uint16_t n)
{
	return (ld32(Q_USED(RX) + VRING_USED_ELEM(n % QNUM) + 4));
}

/* --- bring-up, as Linux's driver does it --- */

static void
entry(int v)
{
	uint64_t	e = bar2 + (uint64_t)v * PCI_MSIX_ENTRY_SIZE;

	mm_wr(e + PCI_MSIX_ENTRY_LOWER_ADDR, 4, GOOD_LO(v));
	mm_wr(e + PCI_MSIX_ENTRY_UPPER_ADDR, 4, 0);
	mm_wr(e + PCI_MSIX_ENTRY_DATA, 4, GOOD_DATA(v));
	mm_wr(e + PCI_MSIX_ENTRY_VECTOR_CTRL, 4, 0);
}

static uint32_t
msix_cap(void)
{
	uint32_t	at;
	int		n;

	at = cfg_rd(PCI_CAPABILITY_LIST, 1);
	for (n = 0; at != 0 && n < 16; n++, at = cfg_rd(at + 1, 1))
		if (cfg_rd(at, 1) == PCI_CAP_ID_MSIX)
			return (at);
	return (0);
}

/* The driver's dance: every queue, each with a vector of its own. */
static void
bring_up(void)
{
	uint32_t	ctl = msix_cap() + PCI_MSIX_FLAGS;
	int		q;

	memset(gpa(Q_DESC(0)), 0, NQ * 0x1000);
	memset(avail_idx, 0, sizeof(avail_idx));
	memset(next_desc, 0, sizeof(next_desc));
	cfg_wr(PCI_COMMAND, 2, PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER);
	com_wr(VIRTIO_PCI_COMMON_STATUS, 1, 0);
	com_wr(VIRTIO_PCI_COMMON_STATUS, 1, VIRTIO_S_ACKNOWLEDGE |
	    VIRTIO_S_DRIVER);
	com_wr(VIRTIO_PCI_COMMON_GFSELECT, 4, 0);
	com_wr(VIRTIO_PCI_COMMON_GF, 4, 0);
	com_wr(VIRTIO_PCI_COMMON_GFSELECT, 4, 1);
	com_wr(VIRTIO_PCI_COMMON_GF, 4, VF_VERSION_1);
	com_wr(VIRTIO_PCI_COMMON_STATUS, 1, VIRTIO_S_ACKNOWLEDGE |
	    VIRTIO_S_DRIVER | VIRTIO_S_FEATURES_OK);
	cfg_wr(ctl, 2, PCI_MSIX_FLAGS_ENABLE);
	com_wr(VIRTIO_PCI_COMMON_MSIX, 2, 0);
	entry(0);
	for (q = 0; q < NQ; q++) {
		com_wr(VIRTIO_PCI_COMMON_Q_SELECT, 2, (uint32_t)q);
		com_wr(VIRTIO_PCI_COMMON_Q_SIZE, 2, QNUM);
		com_wr(VIRTIO_PCI_COMMON_Q_DESCLO, 4, (uint32_t)Q_DESC(q));
		com_wr(VIRTIO_PCI_COMMON_Q_DESCHI, 4, 0);
		com_wr(VIRTIO_PCI_COMMON_Q_AVAILLO, 4, (uint32_t)Q_AVAIL(q));
		com_wr(VIRTIO_PCI_COMMON_Q_AVAILHI, 4, 0);
		com_wr(VIRTIO_PCI_COMMON_Q_USEDLO, 4, (uint32_t)Q_USED(q));
		com_wr(VIRTIO_PCI_COMMON_Q_USEDHI, 4, 0);
		com_wr(VIRTIO_PCI_COMMON_Q_MSIX, 2, (uint32_t)q + 1);
		entry(q + 1);
		com_wr(VIRTIO_PCI_COMMON_Q_ENABLE, 2, 1);
	}
	com_wr(VIRTIO_PCI_COMMON_STATUS, 1, STATUS_LIVE);
}

/*
 * One control request of len bytes: the status the device answered,
 * the response's info after it at RESP + 4.
 */
static uint32_t
ctl(const void *req, uint32_t len)
{
	uint16_t	u = used_idx(CTL), d = next_desc[CTL];

	memcpy(gpa(REQ), req, len);
	memset(gpa(RESP), 0xee, 4 + 64);
	desc_set(CTL, d, REQ, len, DESC_F_NEXT, (uint16_t)(d + 1));
	desc_set(CTL, (uint16_t)(d + 1), RESP, resp_len, DESC_F_WRITE, 0);
	next_desc[CTL] = (uint16_t)((d + 2) % QNUM);
	push(CTL, d);
	if (used_idx(CTL) != (uint16_t)(u + 1))
		return (0);
	return (ld32(RESP));
}

static uint32_t
pcm_s(uint32_t code, uint32_t sid)
{
	struct virtio_snd_pcm_hdr	h;

	memset(&h, 0, sizeof(h));
	h.hdr.code = code;
	h.stream_id = sid;
	return (ctl(&h, sizeof(h)));
}

static uint32_t
pcm(uint32_t code)
{
	return (pcm_s(code, 0));
}

static uint32_t
set_params_s(uint32_t buffer, uint32_t period, uint8_t rate, uint32_t sid)
{
	struct virtio_snd_pcm_set_params	p;

	memset(&p, 0, sizeof(p));
	p.hdr.hdr.code = VIRTIO_SND_R_PCM_SET_PARAMS;
	p.hdr.stream_id = sid;
	p.buffer_bytes = buffer;
	p.period_bytes = period;
	p.channels = 2;
	p.format = VIRTIO_SND_PCM_FMT_S16;
	p.rate = rate;
	return (ctl(&p, sizeof(p)));
}

static uint32_t
set_params(uint32_t buffer, uint32_t period, uint8_t rate)
{
	return (set_params_s(buffer, period, rate, 0));
}

/*
 * Message k of len frame bytes, each byte the message's own (k + 1),
 * for stream sid; with no status buffer when nostat.
 */
static void
tx(int k, uint32_t len, uint32_t sid, int nostat)
{
	struct virtio_snd_pcm_xfer	x;
	uint16_t			d = next_desc[TX];

	x.stream_id = sid;
	memcpy(gpa(XFER + (uint64_t)k * 16), &x, sizeof(x));
	memset(gpa(PCM + (uint64_t)k * 0x1000), k + 1, len);
	memset(gpa(STAT + (uint64_t)k * 16), 0xee, 8);
	desc_set(TX, d, XFER + (uint64_t)k * 16, sizeof(x), DESC_F_NEXT,
	    (uint16_t)((d + 1) % QNUM));
	desc_set(TX, (uint16_t)((d + 1) % QNUM), PCM + (uint64_t)k * 0x1000,
	    len, nostat ? 0 : DESC_F_NEXT, (uint16_t)((d + 2) % QNUM));
	if (!nostat)
		desc_set(TX, (uint16_t)((d + 2) % QNUM), STAT +
		    (uint64_t)k * 16, 8, DESC_F_WRITE, 0);
	next_desc[TX] = (uint16_t)((d + 3) % QNUM);
	push(TX, d);
}

/*
 * Rx message k of len frame bytes for stream sid, its frames 0xee; with
 * its frames readable when rd, as no driver sends them.
 */
static void
rx(int k, uint32_t len, uint32_t sid, int rd)
{
	struct virtio_snd_pcm_xfer	x;
	uint16_t			d = next_desc[RX];

	x.stream_id = sid;
	memcpy(gpa(XFER + 0x800 + (uint64_t)k * 16), &x, sizeof(x));
	memset(gpa(RXPCM + (uint64_t)k * 0x1000), 0xee, len);
	memset(gpa(RXSTAT + (uint64_t)k * 16), 0xee, 8);
	desc_set(RX, d, XFER + 0x800 + (uint64_t)k * 16, sizeof(x),
	    DESC_F_NEXT, (uint16_t)((d + 1) % QNUM));
	desc_set(RX, (uint16_t)((d + 1) % QNUM), RXPCM + (uint64_t)k * 0x1000,
	    len, DESC_F_NEXT | (rd ? 0 : DESC_F_WRITE),
	    (uint16_t)((d + 2) % QNUM));
	desc_set(RX, (uint16_t)((d + 2) % QNUM), RXSTAT + (uint64_t)k * 16, 8,
	    DESC_F_WRITE, 0);
	next_desc[RX] = (uint16_t)((d + 3) % QNUM);
	push(RX, d);
}

/* The status message k got: VIRTIO_SND_S_OK when played. */
static uint32_t
stat(int k)
{
	return (ld32(STAT + (uint64_t)k * 16));
}

/* One record off the monitor's end in WAIT_MS: 1, or 0. */
static int
record(int s, struct snd_play *p)
{
	struct pollfd	pf;

	pf.fd = s;
	pf.events = POLLIN;
	if (poll(&pf, 1, WAIT_MS) != 1)
		return (0);
	return (read(s, p, sizeof(*p)) == (ssize_t)sizeof(*p) &&
	    p->op == SND_PLAY && p->frames == SND_PERIOD_FRAMES);
}

/* No record in ms. */
static int
quiet(int s, int ms)
{
	struct pollfd	pf;

	pf.fd = s;
	pf.events = POLLIN;
	return (poll(&pf, 1, ms) == 0);
}

static void
credit(int s, uint32_t n)
{
	struct snd_credit	c;

	c.op = SND_CREDIT;
	c.n = n;
	if (write(s, &c, sizeof(c)) != (ssize_t)sizeof(c))
		err(1, "credit");
}

/* len bytes at p all c. */
static int
all(const uint8_t *p, uint32_t len, uint8_t c)
{
	uint32_t	i;

	for (i = 0; i < len; i++)
		if (p[i] != c)
			return (0);
	return (1);
}

/* --- the tests --- */

static void
test_function(void)
{
	struct virtio_snd_config	c;
	uint32_t			at, type, seen = 0;
	int				n;

	printf("the function\n");
	tally_check(cfg_rd(PCI_VENDOR_ID, 2) == 0x1af4 &&
	    cfg_rd(PCI_DEVICE_ID, 2) == 0x1059 &&
	    cfg_rd(PCI_SUBSYSTEM_ID, 2) == 25,
	    "ids: 1af4:1059, subsystem 25");
	at = cfg_rd(PCI_CAPABILITY_LIST, 1);
	for (n = 0; n < 4 && at != 0; n++, at = cfg_rd(at + 1, 1)) {
		type = cfg_rd(at + VIRTIO_PCI_CAP_CFG_TYPE, 1);
		seen |= 1U << type;
		if (type == VIRTIO_PCI_CAP_NOTIFY_CFG)
			tally_check(cfg_rd(at + VIRTIO_PCI_CAP_LENGTH, 4) ==
			    NQ * VPCI_NOTIFY_MULT,
			    "notify: a queue's address each");
		if (type == VIRTIO_PCI_CAP_DEVICE_CFG)
			tally_check(cfg_rd(at + VIRTIO_PCI_CAP_OFFSET, 4) ==
			    VPCI_DEVICE && cfg_rd(at + VIRTIO_PCI_CAP_LENGTH,
			    4) == sizeof(c), "device config: 16 bytes at 0x2000");
	}
	tally_check(seen == (1U << VIRTIO_PCI_CAP_COMMON_CFG |
	    1U << VIRTIO_PCI_CAP_NOTIFY_CFG | 1U << VIRTIO_PCI_CAP_ISR_CFG |
	    1U << VIRTIO_PCI_CAP_DEVICE_CFG) && cfg_rd(at, 1) == PCI_CAP_ID_MSIX &&
	    cfg_rd(at + PCI_MSIX_FLAGS, 2) == NQ,
	    "caps: common, notify, ISR, device; MSI-X of five vectors");
	cfg_wr(PCI_COMMAND, 2, PCI_COMMAND_MEMORY);
	tally_check(com_rd(VIRTIO_PCI_COMMON_NUMQ, 2) == NQ, "four queues");
	tally_check(mm_rd(bar0 + VPCI_DEVICE, 4) == 0 &&
	    mm_rd(bar0 + VPCI_DEVICE + 4, 4) == 2 &&
	    mm_rd(bar0 + VPCI_DEVICE + 8, 4) == 0 &&
	    mm_rd(bar0 + VPCI_DEVICE + 12, 4) == 0 &&
	    mm_rd(bar0 + VPCI_DEVICE + 16, 4) == 0,
	    "config: no jack, two streams, no channel map, nothing past it");
	com_wr(VIRTIO_PCI_COMMON_Q_SELECT, 2, 3);
	tally_check(com_rd(VIRTIO_PCI_COMMON_Q_NOFF, 2) == 3 &&
	    com_rd(VIRTIO_PCI_COMMON_Q_SIZE, 2) == QNUM,
	    "queue 3: its notify offset 3, 64 entries");
	com_wr(VIRTIO_PCI_COMMON_Q_SELECT, 2, 4);
	tally_check(com_rd(VIRTIO_PCI_COMMON_Q_SIZE, 2) == 0,
	    "queue 4: none");
}

static void
test_control(void)
{
	struct virtio_snd_query_info	qi;
	struct virtio_snd_pcm_info	info;

	printf("the control queue\n");
	bring_up();
	memset(&qi, 0, sizeof(qi));
	qi.hdr.code = VIRTIO_SND_R_PCM_INFO;
	qi.count = 1;
	qi.size = sizeof(info);
	tally_check(ctl(&qi, sizeof(qi)) == VIRTIO_SND_S_OK,
	    "PCM_INFO: OK");
	memcpy(&info, gpa(RESP + 4), sizeof(info));
	tally_check(info.formats == 1ULL << VIRTIO_SND_PCM_FMT_S16 &&
	    info.rates == 1ULL << VIRTIO_SND_PCM_RATE_48000 &&
	    info.direction == VIRTIO_SND_D_OUTPUT &&
	    info.channels_min == 2 && info.channels_max == 2 &&
	    info.features == 0,
	    "PCM_INFO: S16, 48 kHz, stereo, output, no feature");
	qi.count = 2;
	tally_check(ctl(&qi, sizeof(qi)) == VIRTIO_SND_S_OK &&
	    memcpy(&info, gpa(RESP + 4 + sizeof(info)), sizeof(info)) &&
	    info.direction == VIRTIO_SND_D_INPUT &&
	    info.rates == 1ULL << VIRTIO_SND_PCM_RATE_48000 &&
	    info.channels_min == 2 && info.channels_max == 2,
	    "PCM_INFO of two streams: the second 48 kHz stereo input");
	qi.count = 3;
	tally_check(ctl(&qi, sizeof(qi)) == VIRTIO_SND_S_BAD_MSG,
	    "PCM_INFO of three streams: BAD_MSG");
	qi.count = 2;
	resp_len = 4 + 32;
	tally_check(ctl(&qi, sizeof(qi)) == VIRTIO_SND_S_BAD_MSG,
	    "PCM_INFO with no room for two: BAD_MSG");
	resp_len = 4 + 64;
	qi.hdr.code = VIRTIO_SND_R_JACK_INFO;
	qi.count = 1;
	tally_check(ctl(&qi, sizeof(qi)) == VIRTIO_SND_S_BAD_MSG,
	    "JACK_INFO: BAD_MSG");
	tally_check(pcm(VIRTIO_SND_R_CTL_INFO) == VIRTIO_SND_S_NOT_SUPP,
	    "a control element's request: NOT_SUPP");
	tally_check(set_params(8 * SND_PERIOD_BYTES, SND_PERIOD_BYTES,
	    VIRTIO_SND_PCM_RATE_44100) == VIRTIO_SND_S_NOT_SUPP,
	    "SET_PARAMS at 44.1 kHz: NOT_SUPP");
	tally_check(set_params(SND_PERIOD_BYTES + 4, SND_PERIOD_BYTES,
	    VIRTIO_SND_PCM_RATE_48000) == VIRTIO_SND_S_BAD_MSG,
	    "SET_PARAMS, a buffer not whole periods: BAD_MSG");
	tally_check(pcm(VIRTIO_SND_R_PCM_START) == VIRTIO_SND_S_BAD_MSG,
	    "START before PREPARE: BAD_MSG");
	tally_check(set_params(8 * SND_PERIOD_BYTES, SND_PERIOD_BYTES,
	    VIRTIO_SND_PCM_RATE_48000) == VIRTIO_SND_S_OK &&
	    pcm(VIRTIO_SND_R_PCM_PREPARE) == VIRTIO_SND_S_OK &&
	    pcm(VIRTIO_SND_R_PCM_START) == VIRTIO_SND_S_OK,
	    "SET_PARAMS, PREPARE, START: OK");
	tally_check(halts == 0, "no halt");
}

static void
test_play(void)
{
	struct snd_play	p;
	int		k, ok;

	printf("the play\n");
	for (k = 0; k < 6; k++)
		tx(k, SND_PERIOD_BYTES, 0, 0);
	for (k = 0, ok = 1; k < SND_WINDOW; k++)
		ok = ok && record(mon, &p) && all(p.pcm, SND_PERIOD_BYTES,
		    (uint8_t)(k + 1));
	tally_check(ok, "four periods out, in order, each its message's");
	tally_check(quiet(mon, 100), "the window full: no fifth");
	tally_check(used_at(4) && stat(0) == VIRTIO_SND_S_OK &&
	    stat(3) == VIRTIO_SND_S_OK && stat(4) == 0xeeeeeeeeU,
	    "four messages complete, OK; the fifth held");
	credit(mon, 2);
	tally_check(record(mon, &p) && all(p.pcm, SND_PERIOD_BYTES, 5) &&
	    record(mon, &p) && all(p.pcm, SND_PERIOD_BYTES, 6) &&
	    used_at(6), "two credits: two more out, complete");
	credit(mon, 1);
	tx(6, 100 * SND_FRAME_BYTES, 0, 0);
	tally_check(record(mon, &p) && all(p.pcm, 100 * SND_FRAME_BYTES, 7) &&
	    all(p.pcm + 100 * SND_FRAME_BYTES, SND_PERIOD_BYTES -
	    100 * SND_FRAME_BYTES, 0) && used_at(7),
	    "a short message: its frames, then silence; complete");
	tx(7, SND_PERIOD_BYTES, 0, 0);
	tx(8, SND_PERIOD_BYTES, 0, 0);
	tally_check(pcm(VIRTIO_SND_R_PCM_STOP) == VIRTIO_SND_S_OK &&
	    used_at(9) && stat(8) == VIRTIO_SND_S_OK,
	    "STOP: what was held complete");
	tally_check(halts == 0, "no halt");
}

/* The monitor's hang-up: the guest plays on, to nothing. */
static void
test_gone(void)
{
	int	k;

	printf("the monitor gone\n");
	(void)close(mon);
	tally_check(pcm(VIRTIO_SND_R_PCM_START) == VIRTIO_SND_S_OK,
	    "START again");
	for (k = 9; k < 14; k++)
		tx(k, SND_PERIOD_BYTES, 0, 0);
	tally_check(used_at(14) && stat(13) == VIRTIO_SND_S_OK,
	    "the monitor gone: played to nothing, complete on the clock");
	tally_check(halts == 0, "no halt");
}

static void
test_record(void)
{
	struct snd_play	p;
	int		k, ok;

	printf("the record\n");
	tally_check(set_params_s(4 * SND_PERIOD_BYTES, SND_PERIOD_BYTES,
	    VIRTIO_SND_PCM_RATE_48000, 1) == VIRTIO_SND_S_OK &&
	    pcm_s(VIRTIO_SND_R_PCM_PREPARE, 1) == VIRTIO_SND_S_OK &&
	    pcm_s(VIRTIO_SND_R_PCM_START, 1) == VIRTIO_SND_S_OK,
	    "capture: SET_PARAMS, PREPARE, START");
	for (k = 0; k < 2; k++)
		rx(k, SND_PERIOD_BYTES, 1, 0);
	tally_check(used_q(RX, 2) && all(gpa(RXPCM), SND_PERIOD_BYTES, 0) &&
	    all(gpa(RXPCM + 0x1000), SND_PERIOD_BYTES, 0) &&
	    ld32(RXSTAT) == VIRTIO_SND_S_OK && rx_used_len(1) ==
	    SND_PERIOD_BYTES + 8,
	    "no microphone: silence on the clock, used frames and status");
	/* Six messages held; two periods sent: in order, among them. */
	for (k = 2; k < 8; k++)
		rx(k, SND_PERIOD_BYTES, 1, 0);
	p.op = SND_REC;
	p.frames = SND_PERIOD_FRAMES;
	for (k = 0; k < 2; k++) {
		memset(p.pcm, 0x41 + k, sizeof(p.pcm));
		if (write(mon, &p, sizeof(p)) != (ssize_t)sizeof(p))
			err(1, "rec");
	}
	ok = 0;
	if (used_q(RX, 8))
		for (k = 2; k < 7 && !ok; k++)
			ok = all(gpa(RXPCM + (uint64_t)k * 0x1000),
			    SND_PERIOD_BYTES, 0x41) && all(gpa(RXPCM +
			    (uint64_t)(k + 1) * 0x1000), SND_PERIOD_BYTES,
			    0x42);
	tally_check(ok, "the monitor's periods recorded, in order");
	rx(8, SND_PERIOD_BYTES, 1, 0);
	tally_check(pcm_s(VIRTIO_SND_R_PCM_STOP, 1) == VIRTIO_SND_S_OK &&
	    used_q(RX, 9) && ld32(RXSTAT + 8 * 16) == VIRTIO_SND_S_OK,
	    "capture STOP: what was held complete");
	tally_check(halts == 0, "no halt");
}

static void
test_reset(void)
{
	printf("reset\n");
	tally_check(pcm(VIRTIO_SND_R_PCM_STOP) == VIRTIO_SND_S_OK &&
	    pcm(VIRTIO_SND_R_PCM_RELEASE) == VIRTIO_SND_S_OK,
	    "STOP, RELEASE: OK");
	tally_check(pcm(VIRTIO_SND_R_PCM_PREPARE) == VIRTIO_SND_S_OK &&
	    pcm(VIRTIO_SND_R_PCM_START) == VIRTIO_SND_S_OK &&
	    pcm(VIRTIO_SND_R_PCM_STOP) == VIRTIO_SND_S_OK &&
	    pcm(VIRTIO_SND_R_PCM_RELEASE) == VIRTIO_SND_S_OK,
	    "PREPARE after RELEASE, its parameters kept: an underrun's "
	    "way back");
	tally_check(set_params(8 * SND_PERIOD_BYTES, SND_PERIOD_BYTES,
	    VIRTIO_SND_PCM_RATE_48000) == VIRTIO_SND_S_OK &&
	    pcm(VIRTIO_SND_R_PCM_PREPARE) == VIRTIO_SND_S_OK,
	    "SET_PARAMS, PREPARE");
	tx(0, SND_PERIOD_BYTES, 0, 0);
	bring_up();
	tally_check(pcm(VIRTIO_SND_R_PCM_START) == VIRTIO_SND_S_BAD_MSG &&
	    used_idx(TX) == 0, "a reset: the stream idle, nothing held");
}

/* One hostile message on a fresh device: the guest halted. */
static void
hostile(int k, uint32_t len, uint32_t sid, int nostat, const char *what)
{
	bring_up();
	halts = 0;
	(void)set_params(8 * SND_PERIOD_BYTES, SND_PERIOD_BYTES,
	    VIRTIO_SND_PCM_RATE_48000);
	tx(k, len, sid, nostat);
	tally_check(halts == 1 && halt_why == VMM_HALT_HOSTILE &&
	    (com_rd(VIRTIO_PCI_COMMON_STATUS, 1) & VIRTIO_S_NEEDS_RESET) != 0,
	    "%s", what);
}

static void
test_hostile(void)
{
	printf("hostile\n");
	hostile(0, SND_PERIOD_BYTES, 0, 1, "no status: hostile");
	hostile(0, SND_PERIOD_BYTES, 1, 0, "stream 1: hostile");
	hostile(0, 3, 0, 0, "a part frame: hostile");
	bring_up();
	halts = 0;
	rx(0, SND_PERIOD_BYTES, 0, 0);
	tally_check(halts == 1 && halt_why == VMM_HALT_HOSTILE,
	    "rx for stream 0: hostile");
	bring_up();
	halts = 0;
	rx(0, SND_PERIOD_BYTES, 1, 1);
	tally_check(halts == 1 && halt_why == VMM_HALT_HOSTILE,
	    "rx with frames to read: hostile");
}

static void
fatal_handler(int sig)
{
	(void)signal(sig, SIG_DFL);
	(void)raise(sig);
}

int
main(void)
{
	long	 pg = sysconf(_SC_PAGESIZE);
	uint8_t	*map;
	int	 sv[2];

	tally_plan(44);
	(void)signal(SIGSEGV, fatal_handler);
	(void)signal(SIGBUS, fatal_handler);
	(void)signal(SIGALRM, fatal_handler);
	(void)alarm(WATCHDOG_S);

	map = mmap(NULL, RAM_SIZE + 2 * (size_t)pg, PROT_NONE,
	    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (map == MAP_FAILED)
		err(1, "mmap ram");
	if (mprotect(map + pg, RAM_SIZE, PROT_READ | PROT_WRITE) != 0)
		err(1, "mprotect ram");
	vm.ram = map + pg;
	vm.ram_size = RAM_SIZE;
	vm.vm_fd = -1;
	vm.mem64_end = PCI_MEM64_END;

	printf("--- test_vsnd ---\n");
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0)
		err(1, "socketpair");
	mon = sv[0];
	if (vsnd_start(&vm, sv[1]) != 0)
		errx(1, "the sound device was refused");
	bar0 = cfg_rd(PCI_BASE_ADDRESS_0, 4) & PCI_BASE_ADDRESS_MEM_MASK;
	bar2 = cfg_rd(PCI_BASE_ADDRESS_2, 4) & PCI_BASE_ADDRESS_MEM_MASK;
	cfg_wr(PCI_COMMAND, 2, PCI_COMMAND_MEMORY);

	test_function();
	test_control();
	test_play();
	test_record();
	test_gone();
	test_reset();
	test_hostile();
	vsnd_stop();
	pci_stop();

	return (tally_done());
}
