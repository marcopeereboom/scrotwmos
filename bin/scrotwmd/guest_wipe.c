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

/* guest_wipe.c -- the eGPU's wipe VM's PID 1: see guest_wipe.h. */

#include "bin/scrotwmd/guest.h"
#include "bin/scrotwmd/guest_nv.h"
#include "bin/scrotwmd/guest_wipe.h"

#include <sys/io.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* NVIDIA's own resource manager interface, the driver's SDK (NVSDK). */
#include <nvtypes.h>
#include <nvmisc.h>
#include <nvos.h>
#include <nvstatuscodes.h>
#include <class/cl0040.h>
#include <class/cl0080.h>
#include <class/cl2080.h>
#include <ctrl/ctrl2080/ctrl2080fb.h>
#include <nv-ioctl-numbers.h>
#include <nv-ioctl.h>
#include <nv_escape.h>
#include <nv-unix-nvos-params-wrappers.h>

/* The handles PID 1 names: the client's own are RM's. */
#define WIPE_H_DEVICE	0x5357d000U
#define WIPE_H_SUBDEV	0x5357d001U
#define WIPE_H_MEM	0x5357e000U
#define WIPE_OWNER	0x5357U

/* The driver's state: its two files and the client's objects. */
struct wipe_rm {
	int		ctl;		/* /dev/nvidiactl */
	int		card;		/* /dev/nvidia0, open for the GPU's life */
	NvHandle	client;
};

/* Every allocation, kept till the end: handle and bytes. */
static NvHandle	wipe_h[WIPE_ALLOCS];
static NvU64	wipe_len[WIPE_ALLOCS];

static void
wipe_said(const char *what, NvU32 status)
{
	char	line[128];

	(void)snprintf(line, sizeof(line), "wipe: %s: status 0x%x\n", what,
	    (unsigned int)status);
	guest_say(line);
}

/* Escape nr on fd with len bytes at p: 0, or -1 with errno. */
static int
wipe_io(int fd, unsigned int nr, void *p, size_t len)
{
	return (ioctl(fd, _IOC(_IOC_READ | _IOC_WRITE, NV_IOCTL_MAGIC, nr,
	    len), p));
}

/* An object of class cls under parent, as *h: RM's status. */
static NvU32
wipe_alloc(const struct wipe_rm *rm, NvHandle parent, NvHandle *h,
    NvU32 cls, void *p, NvU32 len)
{
	NVOS21_PARAMETERS	a;

	memset(&a, 0, sizeof(a));
	a.hRoot = rm->client;
	a.hObjectParent = parent;
	a.hObjectNew = *h;
	a.hClass = cls;
	a.pAllocParms = NV_PTR_TO_NvP64(p);
	a.paramsSize = len;
	if (wipe_io(rm->ctl, NV_ESC_RM_ALLOC, &a, sizeof(a)) != 0)
		return (NV_ERR_OPERATING_SYSTEM);
	*h = a.hObjectNew;
	return (a.status);
}

/* Control cmd on object o: RM's status. */
static NvU32
wipe_control(const struct wipe_rm *rm, NvHandle o, NvU32 cmd, void *p,
    NvU32 len)
{
	NVOS54_PARAMETERS	c;

	memset(&c, 0, sizeof(c));
	c.hClient = rm->client;
	c.hObject = o;
	c.cmd = cmd;
	c.params = NV_PTR_TO_NvP64(p);
	c.paramsSize = len;
	if (wipe_io(rm->ctl, NV_ESC_RM_CONTROL, &c, sizeof(c)) != 0)
		return (NV_ERR_OPERATING_SYSTEM);
	return (c.status);
}

/*
 * Allocation i mapped through the card's BAR1 for this call alone, a
 * file of its own: filled with the seed's blocks from page first on, or
 * checked against them; then unmapped, the allocation kept.  0, or -1
 * said.
 */
static int
wipe_pass(const struct wipe_rm *rm, size_t i, const uint8_t seed[WIPE_SEED],
    uint64_t first, int fill)
{
	nv_ioctl_nvos33_parameters_with_fd	m;
	nv_ioctl_register_fd_t			r;
	NVOS34_PARAMETERS			u;
	void					*p;
	int					 fd, rc = -1;

	if ((fd = open(WIPE_CARD, O_RDWR | O_CLOEXEC)) == -1) {
		guest_say("wipe: no " WIPE_CARD "\n");
		return (-1);
	}
	r.ctl_fd = rm->ctl;
	memset(&m, 0, sizeof(m));
	m.params.hClient = rm->client;
	m.params.hDevice = WIPE_H_DEVICE;
	m.params.hMemory = wipe_h[i];
	m.params.length = wipe_len[i];
	m.fd = fd;
	if (wipe_io(fd, NV_ESC_REGISTER_FD, &r, sizeof(r)) != 0) {
		guest_say("wipe: the card's file not registered\n");
		goto out;
	}
	if (wipe_io(rm->ctl, NV_ESC_RM_MAP_MEMORY, &m, sizeof(m)) != 0 ||
	    m.params.status != NV_OK) {
		wipe_said("a buffer not mapped", m.params.status);
		goto out;
	}
	p = mmap(NULL, wipe_len[i], PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p != MAP_FAILED) {
		if (fill) {
			wipe_fill(p, wipe_len[i], seed, first);
			/* The write-combine buffers out to the card. */
			__asm__ volatile("sfence" ::: "memory");
			rc = 0;
		} else if ((rc = wipe_check(p, wipe_len[i], seed, first)) != 0)
			guest_say("wipe: a page read back is not its fill\n");
		(void)munmap(p, wipe_len[i]);
	} else
		guest_say("wipe: a buffer not mapped into PID 1\n");
	memset(&u, 0, sizeof(u));
	u.hClient = rm->client;
	u.hDevice = WIPE_H_DEVICE;
	u.hMemory = wipe_h[i];
	u.pLinearAddress = m.params.pLinearAddress;
	if (wipe_io(rm->ctl, NV_ESC_RM_UNMAP_MEMORY, &u, sizeof(u)) != 0 ||
	    u.status != NV_OK) {
		wipe_said("a buffer not unmapped", u.status);
		rc = -1;
	}
out:
	(void)close(fd);
	return (rc);
}

/* The heap's size in KiB, RM's own count; 0 said. */
static NvU32
wipe_heap(const struct wipe_rm *rm)
{
	NV2080_CTRL_FB_GET_INFO_V2_PARAMS	fi;
	NvU32					st;

	memset(&fi, 0, sizeof(fi));
	fi.fbInfoListSize = 1;
	fi.fbInfoList[0].index = NV2080_CTRL_FB_INFO_INDEX_HEAP_SIZE;
	if ((st = wipe_control(rm, WIPE_H_SUBDEV,
	    NV2080_CTRL_CMD_FB_GET_INFO_V2, &fi, sizeof(fi))) != NV_OK) {
		wipe_said("the heap's size not read", st);
		return (0);
	}
	return (fi.fbInfoList[0].data);
}

/*
 * The card's memory taken, WIPE_ROUND bytes at a time and smaller down
 * to WIPE_ROUND_MIN as the driver gives less, each in the card's memory
 * alone, each filled as it comes: their count, or -1 said.
 */
static int
wipe_take(const struct wipe_rm *rm, const uint8_t seed[WIPE_SEED],
    uint64_t *filled)
{
	NV_MEMORY_ALLOCATION_PARAMS	a;
	NvU64				round = WIPE_ROUND;
	NvU32				st;
	size_t				n = 0;

	*filled = 0;
	while (round >= WIPE_ROUND_MIN) {
		if (n == WIPE_ALLOCS) {
			guest_say("wipe: more allocations than WIPE_ALLOCS\n");
			return (-1);
		}
		memset(&a, 0, sizeof(a));
		a.owner = WIPE_OWNER;
		a.type = NVOS32_TYPE_IMAGE;
		/*
		 * NV01_MEMORY_LOCAL_USER is the card's memory alone: RM
		 * gives none other in its place.  Write-combined: the CPU
		 * caches no read of it, so a read back is the card's.
		 */
		a.attr = DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
		    DRF_DEF(OS32, _ATTR, _PHYSICALITY, _ALLOW_NONCONTIGUOUS) |
		    DRF_DEF(OS32, _ATTR, _PAGE_SIZE, _HUGE) |
		    DRF_DEF(OS32, _ATTR, _COHERENCY, _WRITE_COMBINE);
		a.size = round;
		wipe_h[n] = WIPE_H_MEM + (NvHandle)n;
		st = wipe_alloc(rm, WIPE_H_DEVICE, &wipe_h[n],
		    NV01_MEMORY_LOCAL_USER, &a, sizeof(a));
		if (st == NV_ERR_NO_MEMORY) {
			round >>= 1;
			continue;
		}
		if (st != NV_OK) {
			wipe_said("a buffer not made", st);
			return (-1);
		}
		if (DRF_VAL(OS32, _ATTR, _COHERENCY, a.attr) !=
		    NVOS32_ATTR_COHERENCY_WRITE_COMBINE || a.size != round) {
			guest_say("wipe: a buffer not write-combined, or not "
			    "its size\n");
			return (-1);
		}
		wipe_len[n] = a.size;
		if (wipe_pass(rm, n, seed, *filled / WIPE_PAGE, 1) != 0)
			return (-1);
		*filled += a.size;
		n++;
	}
	return ((int)n);
}

/* The proof of filled bytes for seed to its VMM (WIPE_PORT): 0, or -1. */
static int
wipe_prove(const uint8_t seed[WIPE_SEED], uint64_t filled)
{
	uint8_t	proof[WIPE_PROOF];
	size_t	i;

	wipe_proof(seed, filled, proof);
	if (ioperm(WIPE_PORT, 1, 1) != 0)
		return (-1);
	for (i = 0; i < sizeof(proof); i++)
		outb(proof[i], WIPE_PORT);
	return (0);
}

int
guest_wipe(const uint8_t seed[WIPE_SEED])
{
	struct gnv_node				nodes[GNV_NODES_MAX];
	struct wipe_rm				rm;
	NV0080_ALLOC_PARAMETERS			d;
	NV2080_ALLOC_PARAMETERS			s;
	NV2080_CTRL_FB_FLUSH_GPU_CACHE_PARAMS	fl;
	NvHandle				h;
	char					line[128];
	uint64_t				filled, first;
	NvU32					st, heap;
	int					proc, dev, n, i, ok = -1;

	memset(&rm, 0, sizeof(rm));
	rm.ctl = rm.card = -1;
	proc = open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	dev = open("/dev", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (proc == -1 || dev == -1 ||
	    (n = gnv_devices(proc, nodes, GNV_NODES_MAX, 0)) <= 0 ||
	    gnv_nodes(dev, nodes, n, 0, 0) != 0)
		goto out;
	/* The card first: its open starts the GPU, and holds it up. */
	if ((rm.card = open(WIPE_CARD, O_RDWR | O_CLOEXEC)) == -1 ||
	    (rm.ctl = open(WIPE_CTL, O_RDWR | O_CLOEXEC)) == -1) {
		guest_say("wipe: no " WIPE_CARD " or " WIPE_CTL "\n");
		goto out;
	}
	h = 0;
	if ((st = wipe_alloc(&rm, 0, &h, NV01_ROOT_CLIENT, NULL, 0)) !=
	    NV_OK) {
		wipe_said("no client", st);
		goto out;
	}
	rm.client = h;
	memset(&d, 0, sizeof(d));
	d.hClientShare = rm.client;
	h = WIPE_H_DEVICE;
	if ((st = wipe_alloc(&rm, rm.client, &h, NV01_DEVICE_0, &d,
	    sizeof(d))) != NV_OK) {
		wipe_said("no device", st);
		goto out;
	}
	memset(&s, 0, sizeof(s));
	h = WIPE_H_SUBDEV;
	if ((st = wipe_alloc(&rm, WIPE_H_DEVICE, &h, NV20_SUBDEVICE_0, &s,
	    sizeof(s))) != NV_OK) {
		wipe_said("no subdevice", st);
		goto out;
	}
	if ((heap = wipe_heap(&rm)) == 0 ||
	    (n = wipe_take(&rm, seed, &filled)) <= 0) {
		if (n == 0)
			guest_say("wipe: the driver gave no buffer\n");
		goto out;
	}
	/*
	 * The writes still in the card's hub flushed to its L2, the L2
	 * written back and dropped: the reads are the memory's.
	 */
	memset(&fl, 0, sizeof(fl));
	fl.flags = DRF_DEF(2080, _CTRL_FB_FLUSH_GPU_CACHE_FLAGS, _WRITE_BACK,
	    _YES) | DRF_DEF(2080, _CTRL_FB_FLUSH_GPU_CACHE_FLAGS, _INVALIDATE,
	    _YES) | DRF_DEF(2080, _CTRL_FB_FLUSH_GPU_CACHE_FLAGS, _FLUSH_MODE,
	    _FULL_CACHE) | DRF_DEF(2080, _CTRL_FB_FLUSH_GPU_CACHE_FLAGS,
	    _FB_FLUSH, _YES);
	if ((st = wipe_control(&rm, WIPE_H_SUBDEV,
	    NV2080_CTRL_CMD_FB_FLUSH_GPU_CACHE, &fl, sizeof(fl))) != NV_OK) {
		wipe_said("the card's cache not flushed", st);
		goto out;
	}
	for (i = 0, first = 0; i < n; first += wipe_len[i] / WIPE_PAGE, i++)
		if (wipe_pass(&rm, (size_t)i, seed, first, 0) != 0)
			goto out;
	(void)snprintf(line, sizeof(line), "wipe: %llu MiB of a heap of %u "
	    "MiB filled and read back\n", (unsigned long long)(filled >> 20),
	    (unsigned int)(heap >> 10));
	guest_say(line);
	if (wipe_prove(seed, filled) != 0) {
		guest_say("wipe: the proof's port not had\n");
		goto out;
	}
	ok = 0;
out:
	if (rm.ctl != -1)
		(void)close(rm.ctl);
	if (rm.card != -1)
		(void)close(rm.card);
	if (dev != -1)
		(void)close(dev);
	if (proc != -1)
		(void)close(proc);
	return (ok);
}
