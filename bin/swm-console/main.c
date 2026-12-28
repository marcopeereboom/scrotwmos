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
 * swm-console -- a Wayland compositor's output in a browser.
 *
 * A client of the compositor.  It copies the first output with
 * wlr-screencopy when the output has damage, finds the tiles that changed
 * inside the damage, and sends those to one browser over a WebSocket:
 * lossless, or as H.264 when they are many, and lossless again once the
 * picture is still.  A browser with no H.264 decoder has JPEG.
 * The browser's keys and pointer come back through the virtual keyboard
 * and the virtual pointer.
 *
 * Flow control: the browser says when it has painted a frame, and from
 * that come the link's rate and its round trip.  A copy starts while the
 * bytes out are fewer than the link carries in a round trip and SLACK_US,
 * so a long link stays full, and a slow one has no long queue.  The
 * compositor joins the damage of the frames between: a slow link skips
 * frames.
 *
 * A headless output takes the size of the page in its device's pixels, so
 * a pixel of the desktop is a pixel of the browser's.  Its scale stays the
 * compositor's own setting.  A real monitor keeps its mode, and the page
 * scales the picture.
 *
 * It listens on loopback alone and wants the token it prints at start.
 *
 * With new or attach (desk.c), the page has a menu.  To show another
 * desktop, this program starts itself again (go_on), with its listening
 * socket and its token; with no desktop to show, it is "away" and serves
 * the menu alone.  connect (connect.c) runs it on another machine.
 */

#include <sys/mman.h>
#include <sys/param.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <netinet/in.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <libwebsockets.h>
#include <turbojpeg.h>
#include <wayland-client.h>
#include <wels/codec_api.h>
#include <xkbcommon/xkbcommon.h>
#include <zlib.h>

#include "swm-remote-v1-client.h"
#include "virtual-keyboard-unstable-v1-client.h"
#include "wlr-data-control-unstable-v1-client.h"
#include "wlr-output-management-unstable-v1-client.h"
#include "wlr-screencopy-unstable-v1-client.h"
#include "wlr-virtual-pointer-unstable-v1-client.h"

#include "connect.h"
#include "desk.h"
#include "link.h"
#include "outputs.h"
#include "remote.h"

#define TILE		32		/* a tile's side, pixels */
#define ACROSS(n)	(((n) + TILE - 1) / TILE)	/* tiles of n pixels */
#define NOTCH		6		/* a wheel's least move, as the page sends it */
#define ZLIB_STEP	131072		/* bytes in, between looks at the time */
#define LOSSY_AREA	4		/* over 1/4 of the screen: video */
#define LOSSY_MIN	32768		/* or over these bytes, lossless, and */
#define LOSSY_US	33000		/* the link takes this long for them */
#define TRIAL_US	20000		/* the most that zlib may try */
#define MOTION_AREA	65536		/* lossy pixels that change again: video */
#define MOTION_US	2000000		/* a tile's motion lasts after its last */
#define JPEG_QUALITY	80
#define VIDEO_QP	26		/* H.264's best: near JPEG at 80 */
#define VIDEO_QP_MAX	42		/* and its worst, on a slow link */
#define VIDEO_THREADS	4
#define VIDEO_AREA	(36864 * 256)	/* H.264 level 5.2's most pixels */
#define SHARPEN_MS	200		/* no frame since a paint: lossless */
#define SHARPEN_US	15000		/* a part of it, for zlib and the link */
#define SHARPEN_MIN	(8 * TILE * TILE)	/* a part's pixels */
#define SHARPEN_MAX	(1 << 18)
#define HDR_LEN		12		/* a frame's header */
#define MAX_KEY		248		/* evdev codes the keymap covers */
#define MAX_DIM		16384

#define CLIP_MAX	(1 << 20)	/* the page's text, bytes: a pipe's most */

#define CLIP_OURS	"application/x-swm-console"	/* marks it */

#define MIN_WIDTH	320		/* the least the page may ask */
#define MIN_HEIGHT	200
#define MAX_ASK		8192		/* the most, either way */

#define ENC_ZLIB	0
#define ENC_JPEG	1
#define ENC_H264	2
#define MSG_TEXT	3		/* no frame: the desktop's text */
#define MSG_MENU	4		/* nor this: what the menu shows */

static struct wl_display			*dpy;
static struct wl_shm				*shm;
static struct wl_seat				*seat;
static struct wl_output				*output;
static struct zwlr_screencopy_manager_v1	*copy_mgr;
static struct zwp_virtual_keyboard_manager_v1	*kbd_mgr;
static struct zwlr_virtual_pointer_manager_v1	*ptr_mgr;
static struct zwp_virtual_keyboard_v1		*kbd;
static struct zwlr_virtual_pointer_v1		*ptr;
static struct xkb_state				*xkb;
static int					 keymap_fd;
static uint32_t					 keymap_len;

static struct zwlr_data_control_manager_v1	*clip_mgr;
static struct zwlr_data_control_device_v1	*clip_dev;

static char		 out_name[64];	/* the output shown */
static uint32_t		 ask_w, ask_h;	/* the page's; 0: none */
static uint32_t		 try_w, try_h;	/* the last asked for */
static bool		 attached;	/* the desktop is off the monitor */

static struct zwlr_screencopy_frame_v1		*frame;
static bool		 asked;		/* frame has its buffer */

/* Two copies of the output: one fills while the other is encoded. */
struct shot {
	struct wl_buffer	*buf;
	uint32_t		*px;
	uint32_t		 x1, y1, x2, y2;	/* the damage */
};
static struct shot	 shots[2];
static uint32_t		 first, nready;	/* those that wait, in order */
static uint32_t		*prev;		/* what the browser has */
static uint32_t		 pw, ph;	/* prev's size: fw x fh, made even */
static uint32_t		 fmt, fw, fh, fstride;
static uint32_t		 want_fmt, want_w, want_h, want_stride;
static bool		 bgr;		/* red is a pixel's low byte */
static uint8_t		*lossy;		/* tiles sent as JPEG or video */
static uint8_t		*dirty;		/* tiles to send */
static uint64_t		*motion;	/* when a tile last went lossy */
static bool		 whole = true;	/* the browser has nothing */

static struct lws_context	*lctx;
static struct lws		*client;
static unsigned char		*out;	/* LWS_PRE, then a frame */
static size_t			 out_len, out_cap;
static uint8_t			 in_buf[1 + CLIP_MAX];	/* a message in */
static size_t			 in_len;
static struct lws		*clip_wsi;	/* the text that is read */
static uint8_t			 clip_buf[LWS_PRE + 1 + CLIP_MAX + 1];
static size_t			 clip_len;
static uint8_t			 text_buf[LWS_PRE + 1 + CLIP_MAX];
static size_t			 text_out;	/* the text to the page */
static uint8_t			*rgba;
static size_t			 rgba_cap;
static struct link		 lk;	/* the way to the page */
static uint32_t			 part = SHARPEN_MIN;	/* of a refresh */
static bool			 out_sent;	/* lws still has a part of out */

static char			 token[TOKEN_LEN + 1];
static bool			 held[MAX_KEY];
static int			 port;
static bool			 verbose;
static char			 sock_path[108];	/* -u: a sun_path */
static volatile sig_atomic_t	 running = 1;

static const char		*desk;		/* NULL: it is not a swm-wl's */
static const char		*away;		/* no desktop: how desk went */
static const char		*next_verb, *next_arg;	/* go_on's */
static bool			 giving, ending;	/* the menu asked */
static bool			 started;	/* the page can be served */
static bool			 broken;	/* by a protocol error */
static int			 listen_fd = -1;
static uint8_t			 menu_buf[LWS_PRE + 4096];
static size_t			 menu_out;	/* the menu to the page */
static struct lws		*ls_wsi;
static pid_t			 ls_pid;
static char			 ls_buf[8192];
static size_t			 ls_len;
static char			 desks[MAX_DESKS][64];	/* the last ls */
static size_t			 ndesks;

static uint64_t
now_us(void)
{
	struct timespec	ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000);
}

static void *
grow(void *p, size_t *cap, size_t need)
{
	if (need <= *cap)
		return (p);
	if ((p = realloc(p, need)) == NULL)
		err(1, "realloc");
	*cap = need;
	return (p);
}

static void
put16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

/* --- The frame to the browser -------------------------------------------- */

static ISVCEncoder	*video;		/* NULL: none yet, or it was refused */
static bool		 video_ok;	/* the page decodes H.264 */
static bool		 video_key;	/* the next frame starts anew */
static int		 video_qp = VIDEO_QP;
static uint8_t		*yuv;

static void
video_free(void)
{
	if (video == NULL)
		return;
	(*video)->Uninitialize(video);
	WelsDestroySVCEncoder(video);
	video = NULL;
}

/* An encoder of the output's size; false when the codec has none. */
static bool
video_open(void)
{
	SEncParamExt		 p;
	SSpatialLayerConfig	*l = &p.sSpatialLayers[0];
	int			 quiet = WELS_LOG_QUIET;

	if (video != NULL)
		return (true);
	if (WelsCreateSVCEncoder(&video) != 0)
		errx(1, "WelsCreateSVCEncoder");
	(*video)->SetOption(video, ENCODER_OPTION_TRACE_LEVEL, &quiet);
	(*video)->GetDefaultParams(video, &p);
	p.iUsageType = CAMERA_VIDEO_REAL_TIME;
	p.iPicWidth = l->iVideoWidth = (int)pw;
	p.iPicHeight = l->iVideoHeight = (int)ph;
	p.fMaxFrameRate = l->fFrameRate = 60;
	p.iRCMode = RC_OFF_MODE;
	p.iTargetBitrate = l->iSpatialBitrate = 50000000;
	l->iDLayerQp = video_qp;
	p.iComplexityMode = LOW_COMPLEXITY;
	p.iNumRefFrame = 1;
	p.uiIntraPeriod = 0;		/* a key frame when asked alone */
	p.bEnableFrameSkip = false;
	p.iMultipleThreadIdc = VIDEO_THREADS;
	l->sSliceArgument.uiSliceMode = SM_FIXEDSLCNUM_SLICE;
	l->sSliceArgument.uiSliceNum = VIDEO_THREADS;
	/* The colors are JPEG's, as turbojpeg makes them. */
	l->bVideoSignalTypePresent = true;
	l->uiVideoFormat = VF_UNDEF;
	l->bFullRange = true;
	l->bColorDescriptionPresent = true;
	l->uiColorPrimaries = CP_BT709;
	l->uiTransferCharacteristics = TRC_IEC61966_2_1;
	l->uiColorMatrix = CM_SMPTE170M;
	if ((*video)->InitializeExt(video, &p) != cmResultSuccess) {
		warnx("no H.264 at %ux%u: JPEG", pw, ph);
		WelsDestroySVCEncoder(video);
		video = NULL;
		return (false);
	}
	free(yuv);
	if ((yuv = malloc((size_t)pw * ph * 3 / 2)) == NULL)
		err(1, "malloc");
	video_key = false;		/* a new encoder's first is one */
	return (true);
}

/*
 * The quality follows the link: a frame of len bytes should take it
 * LOSSY_US at most.
 */
static void
video_adapt(size_t len)
{
	SEncParamExt	p;
	uint64_t	us;
	int		qp = video_qp;

	if (lk.rate == 0)
		return;
	us = link_us(&lk, len);
	if (us > 2 * LOSSY_US)
		qp = MIN(qp + 6, VIDEO_QP_MAX);
	else if (us > LOSSY_US)
		qp = MIN(qp + 2, VIDEO_QP_MAX);
	else if (us < LOSSY_US / 2)
		qp = MAX(qp - 1, VIDEO_QP);
	if (qp == video_qp)
		return;
	if ((*video)->GetOption(video, ENCODER_OPTION_SVC_ENCODE_PARAM_EXT,
	    &p) != cmResultSuccess)
		return;
	p.sSpatialLayers[0].iDLayerQp = qp;
	if ((*video)->SetOption(video, ENCODER_OPTION_SVC_ENCODE_PARAM_EXT,
	    &p) == cmResultSuccess)
		video_qp = qp;
}

/* The whole of prev as a video frame at p, room bytes; its length, or 0. */
static size_t
video_encode(uint8_t *p, size_t room, bool *key)
{
	tjhandle	 tj;
	unsigned char	*plane[3];
	SSourcePicture	 pic;
	SFrameBSInfo	 bs;
	size_t		 len = 0, n;
	int		 i, j;

	plane[0] = yuv;
	plane[1] = yuv + (size_t)pw * ph;
	plane[2] = plane[1] + (size_t)pw * ph / 4;
	if ((tj = tjInitCompress()) == NULL)
		errx(1, "tjInitCompress");
	if (tjEncodeYUVPlanes(tj, (unsigned char *)prev, (int)pw,
	    (int)pw * 4, (int)ph, bgr ? TJPF_RGBX : TJPF_BGRX,
	    plane, NULL, TJSAMP_420, 0) != 0)
		errx(1, "tjEncodeYUVPlanes: %s", tjGetErrorStr2(tj));
	tjDestroy(tj);

	memset(&pic, 0, sizeof(pic));
	pic.iColorFormat = videoFormatI420;
	pic.iPicWidth = (int)pw;
	pic.iPicHeight = (int)ph;
	pic.iStride[0] = (int)pw;
	pic.iStride[1] = pic.iStride[2] = (int)pw / 2;
	for (i = 0; i < 3; i++)
		pic.pData[i] = plane[i];
	pic.uiTimeStamp = (long long)(now_us() / 1000);
	if (video_key)
		(*video)->ForceIntraFrame(video, true);
	video_key = false;
	memset(&bs, 0, sizeof(bs));
	if ((*video)->EncodeFrame(video, &pic, &bs) != cmResultSuccess)
		return (0);
	for (i = 0; i < bs.iLayerNum; i++) {
		n = 0;
		for (j = 0; j < bs.sLayerInfo[i].iNalCount; j++)
			n += (size_t)bs.sLayerInfo[i].pNalLengthInByte[j];
		if (n > room - len)
			return (0);
		memcpy(p + len, bs.sLayerInfo[i].pBsBuf, n);
		len += n;
	}
	*key = bs.eFrameType == videoFrameTypeIDR;
	video_adapt(len);
	return (len);
}

/* The box x1, y1 to x2, y2 of prev as a JPEG at p; its length. */
static size_t
jpeg_encode(uint8_t *p, uint32_t x1, uint32_t y1, uint32_t x2, uint32_t y2)
{
	unsigned long	len = tjBufSize((int)(x2 - x1), (int)(y2 - y1),
	    TJSAMP_420);
	tjhandle	tj;

	if ((tj = tjInitCompress()) == NULL)
		errx(1, "tjInitCompress");
	if (tjCompress2(tj, (unsigned char *)(prev + y1 * pw + x1),
	    (int)(x2 - x1), (int)pw * 4, (int)(y2 - y1),
	    bgr ? TJPF_RGBX : TJPF_BGRX, &p, &len, TJSAMP_420,
	    JPEG_QUALITY, TJFLAG_NOREALLOC | TJFLAG_FASTDCT) != 0)
		errx(1, "tjCompress2: %s", tjGetErrorStr2(tj));
	tjDestroy(tj);
	return (len);
}

/*
 * A rect at p for each run of dirty tiles in a row, and its pixels to
 * rgba when copy says so; the rects' count, the pixels' bytes in *pix.
 */
static uint32_t
put_rects(uint8_t *p, bool copy, size_t *pix)
{
	uint32_t	tw = ACROSS(fw);
	uint32_t	th = ACROSS(fh);
	uint32_t	tx, ty, x, y, w, h, i, j, v, n = 0;
	uint8_t		*q = rgba;

	for (ty = 0; ty < th; ty++)
		for (tx = 0; tx < tw; tx++) {
			if (!dirty[ty * tw + tx])
				continue;
			x = tx * TILE;
			y = ty * TILE;
			while (tx < tw && dirty[ty * tw + tx])
				tx++;
			w = MIN(tx * TILE, fw) - x;
			h = MIN(TILE, fh - y);
			put16(p, x);
			put16(p + 2, y);
			put16(p + 4, w);
			put16(p + 6, h);
			p += 8;
			n++;
			for (j = y; copy && j < y + h; j++)
				for (i = x; i < x + w; i++) {
					v = prev[j * pw + i];
					*q++ = (uint8_t)(v >> (bgr ? 0 : 16));
					*q++ = (uint8_t)(v >> 8);
					*q++ = (uint8_t)(v >> (bgr ? 16 : 0));
					*q++ = 255;
				}
		}
	*pix = (size_t)(q - rgba);
	return (n);
}

/*
 * The len bytes of rgba through zlib to p, room bytes; the length.  As a
 * trial it gives up, with 0, when it takes too long after t0 or gives
 * more than the link takes soon.
 */
static size_t
zlib_encode(uint8_t *p, size_t room, size_t len, bool trial, uint64_t t0)
{
	z_stream	z;
	size_t		n, off = 0;
	int		rv;

	memset(&z, 0, sizeof(z));
	if (deflateInit(&z, 1) != Z_OK)
		errx(1, "deflateInit");
	z.next_out = p;
	z.avail_out = (uInt)room;
	do {
		n = MIN(len - off, ZLIB_STEP);
		z.next_in = rgba + off;
		z.avail_in = (uInt)n;
		off += n;
		rv = deflate(&z, off == len ? Z_FINISH : Z_NO_FLUSH);
		if (rv != (off == len ? Z_STREAM_END : Z_OK))
			errx(1, "deflate");
		if (trial && ((off < len && now_us() - t0 > TRIAL_US) ||
		    (z.total_out > LOSSY_MIN &&
		    link_us(&lk, z.total_out) > LOSSY_US))) {
			(void)deflateEnd(&z);
			return (0);
		}
	} while (off < len);
	len = z.total_out;
	(void)deflateEnd(&z);
	return (len);
}

/*
 * The dirty tiles as one message: the header, a rect for each run of
 * tiles in a row, then the rects' pixels.  They are lossless when they
 * are few, and zlib and the link take them soon.  Tiles that were lossy
 * a short time ago and change again are in motion, and zlib is not tried:
 * a video in a window would wait for it at each frame.  If may_lose, the
 * rest are the whole output as a video frame, of which the page shows the
 * rects, or one rect as a JPEG, the box around the tiles.
 */
static void
send_tiles(uint32_t box_area, bool may_lose)
{
	static const char	*names[] = { "zlib", "jpeg", "h264" };
	uint32_t	 tw = ACROSS(fw);
	uint32_t	 th = ACROSS(fh);
	uint32_t	 tx, ty, w, h, n = 0, area = 0, moving = 0;
	uint32_t	 x1 = fw, y1 = fh, x2 = 0, y2 = 0;
	uint64_t	 t0 = now_us();
	uint8_t		*p;
	size_t		 pix, room, len = 0;
	bool		 key = false;
	int		 enc = ENC_ZLIB;

	for (ty = 0; ty < th; ty++)
		for (tx = 0; tx < tw; tx++) {
			if (!dirty[ty * tw + tx])
				continue;
			w = MIN(TILE, fw - tx * TILE);
			h = MIN(TILE, fh - ty * TILE);
			area += w * h;
			if (t0 - motion[ty * tw + tx] < MOTION_US)
				moving += w * h;
			x1 = MIN(x1, tx * TILE);
			y1 = MIN(y1, ty * TILE);
			x2 = MAX(x2, tx * TILE + w);
			y2 = MAX(y2, ty * TILE + h);
		}
	if (area == 0)
		return;
	room = MAX(compressBound((uLong)area * 4),
	    tjBufSize((int)pw, (int)ph, TJSAMP_420));
	out = grow(out, &out_cap, LWS_PRE + HDR_LEN + (size_t)tw * th * 8 +
	    room);

	if (!may_lose || (area <= fw * fh / LOSSY_AREA &&
	    moving <= MOTION_AREA)) {
		rgba = grow(rgba, &rgba_cap, (size_t)area * 4);
		p = out + LWS_PRE + HDR_LEN;
		n = put_rects(p, true, &pix);
		len = zlib_encode(p + n * 8, room, pix, may_lose, t0);
	}
	if (len == 0) {
		p = out + LWS_PRE + HDR_LEN;
		enc = ENC_JPEG;
		if (video_ok && pw * ph <= VIDEO_AREA && video_open()) {
			n = put_rects(p, false, &pix);
			len = video_encode(p + n * 8, room, &key);
			if (len != 0)
				enc = ENC_H264;
			else {
				warnx("an H.264 frame failed: JPEG");
				video_free();
			}
		}
		if (enc == ENC_JPEG) {
			/* Every tile under the box, the unchanged too. */
			for (ty = y1 / TILE; ty * TILE < y2; ty++)
				for (tx = x1 / TILE; tx * TILE < x2; tx++)
					dirty[ty * tw + tx] = 1;
			put16(p, x1);
			put16(p + 2, y1);
			put16(p + 4, x2 - x1);
			put16(p + 6, y2 - y1);
			n = 1;
			len = jpeg_encode(p + 8, x1, y1, x2, y2);
		}
	}
	for (tx = 0; tx < tw * th; tx++)
		if (dirty[tx]) {
			lossy[tx] = enc != ENC_ZLIB;
			if (lossy[tx])
				motion[tx] = t0;
		}

	len += HDR_LEN + (size_t)n * 8;
	p = out + LWS_PRE;
	p[0] = (uint8_t)enc;
	p[1] = key;
	put16(p + 2, n);
	link_sent(&lk, now_us(), len, !may_lose);
	put16(p + 4, lk.seq);
	put16(p + 6, lk.seq >> 16);
	put16(p + 8, fw);
	put16(p + 10, fh);
	out_len = len;
	if (may_lose)
		part = SHARPEN_MIN;	/* the next refresh starts small */
	if (verbose)
		printf("frame %u enc %s box %u changed %u rects %u bytes %zu "
		    "encode_us %llu qp %d\n", lk.seq, names[enc], box_area, area, n,
		    len, (unsigned long long)(now_us() - t0), video_qp);
	lws_callback_on_writable(client);
}

/* The tiles of the copy's damage that differ from what the browser has. */
static void
diff(struct shot *c)
{
	uint32_t	tw = ACROSS(fw);
	uint32_t	th = ACROSS(fh);
	uint32_t	tx, ty, x, y, w, h, j;
	size_t		row = fstride / 4;
	bool		d;

	memset(dirty, 0, (size_t)tw * th);
	if (whole) {
		c->x1 = c->y1 = 0;
		c->x2 = fw;
		c->y2 = fh;
	}
	for (ty = c->y1 / TILE; ty < th && ty * TILE < c->y2; ty++)
		for (tx = c->x1 / TILE; tx < tw && tx * TILE < c->x2; tx++) {
			x = tx * TILE;
			y = ty * TILE;
			w = MIN(TILE, fw - x);
			h = MIN(TILE, fh - y);
			d = whole;
			for (j = y; j < y + h; j++) {
				if (!d && memcmp(c->px + j * row + x,
				    prev + j * pw + x, w * 4) == 0)
					continue;
				d = true;
				memcpy(prev + j * pw + x, c->px + j * row + x,
				    w * 4);
			}
			dirty[ty * tw + tx] = d;
		}
	whole = false;
}

/* --- The copy of the output ---------------------------------------------- */

static void
make_buffer(void)
{
	static size_t		 size;
	struct wl_shm_pool	*pool;
	uint32_t		 tiles, i;
	uint8_t			*map;
	int			 fd;

	if (shots[0].buf != NULL && want_fmt == fmt && want_w == fw &&
	    want_h == fh && want_stride == fstride)
		return;
	if (want_fmt != WL_SHM_FORMAT_XRGB8888 &&
	    want_fmt != WL_SHM_FORMAT_ARGB8888 &&
	    want_fmt != WL_SHM_FORMAT_XBGR8888 &&
	    want_fmt != WL_SHM_FORMAT_ABGR8888)
		errx(1, "output format 0x%x, not XRGB8888 or XBGR8888",
		    want_fmt);
	if (want_w == 0 || want_h == 0 || want_w > MAX_DIM ||
	    want_h > MAX_DIM || want_stride < want_w * 4 ||
	    want_stride % 4 != 0 ||
	    (uint64_t)want_stride * want_h > INT32_MAX / 2)
		errx(1, "output %ux%u stride %u", want_w, want_h, want_stride);
	if (shots[0].buf != NULL) {
		wl_buffer_destroy(shots[0].buf);
		wl_buffer_destroy(shots[1].buf);
		munmap(shots[0].px, 2 * size);
	}
	nready = 0;			/* a copy of the old size */
	fmt = want_fmt;
	bgr = fmt == WL_SHM_FORMAT_XBGR8888 ||
	    fmt == WL_SHM_FORMAT_ABGR8888;
	fw = want_w;
	fh = want_h;
	fstride = want_stride;
	size = (size_t)fstride * fh;
	if ((fd = memfd_create("swm-console", MFD_CLOEXEC)) == -1 ||
	    ftruncate(fd, (off_t)(2 * size)) == -1)
		err(1, "memfd");
	map = mmap(NULL, 2 * size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED)
		err(1, "mmap");
	pool = wl_shm_create_pool(shm, fd, (int32_t)(2 * size));
	for (i = 0; i < 2; i++) {
		shots[i].px = (uint32_t *)(void *)(map + i * size);
		shots[i].buf = wl_shm_pool_create_buffer(pool,
		    (int32_t)(i * size), (int32_t)fw, (int32_t)fh,
		    (int32_t)fstride, fmt);
	}
	wl_shm_pool_destroy(pool);
	close(fd);
	tiles = ACROSS(fw) * ACROSS(fh);
	free(prev);
	free(lossy);
	free(dirty);
	free(motion);
	pw = (fw + 1) & ~1U;
	ph = (fh + 1) & ~1U;
	video_free();
	prev = calloc((size_t)pw * ph, 4);
	lossy = calloc(tiles, 1);
	dirty = calloc(tiles, 1);
	motion = calloc(tiles, sizeof(*motion));
	if (prev == NULL || lossy == NULL || dirty == NULL || motion == NULL)
		err(1, "calloc");
	whole = true;
	printf("output %ux%u\n", fw, fh);
}

static void
frame_buffer(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t format,
    uint32_t w, uint32_t h, uint32_t stride)
{
	want_fmt = format;
	want_w = w;
	want_h = h;
	want_stride = stride;
}

static void
frame_buffer_done(void *d, struct zwlr_screencopy_frame_v1 *f)
{
	struct shot	*c;

	make_buffer();
	c = &shots[(first + nready) % 2];
	c->x1 = c->y1 = whole ? 0 : UINT32_MAX;
	c->x2 = whole ? fw : 0;
	c->y2 = whole ? fh : 0;
	if (whole)
		zwlr_screencopy_frame_v1_copy(f, c->buf);
	else
		zwlr_screencopy_frame_v1_copy_with_damage(f, c->buf);
	asked = true;
}

static void
frame_damage(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t x,
    uint32_t y, uint32_t w, uint32_t h)
{
	struct shot	*c = &shots[(first + nready) % 2];

	c->x1 = MIN(c->x1, x);
	c->y1 = MIN(c->y1, y);
	c->x2 = MAX(c->x2, MIN(x + w, fw));
	c->y2 = MAX(c->y2, MIN(y + h, fh));
}

static void
frame_ready(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t hi,
    uint32_t lo, uint32_t ns)
{
	zwlr_screencopy_frame_v1_destroy(f);
	frame = NULL;
	nready++;		/* pump sends it: a message may wait */
}

static void
frame_failed(void *d, struct zwlr_screencopy_frame_v1 *f)
{
	zwlr_screencopy_frame_v1_destroy(f);
	frame = NULL;
	nready = 0;
	whole = true;
}

static void
frame_flags(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t flags)
{
}

static void
frame_dmabuf(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t format,
    uint32_t w, uint32_t h)
{
}

static const struct zwlr_screencopy_frame_v1_listener frame_listener = {
	.buffer = frame_buffer,
	.flags = frame_flags,
	.ready = frame_ready,
	.failed = frame_failed,
	.damage = frame_damage,
	.linux_dmabuf = frame_dmabuf,
	.buffer_done = frame_buffer_done,
};

static void
ask_frame(void)
{
	asked = false;
	frame = zwlr_screencopy_manager_v1_capture_output(copy_mgr, 0, output);
	zwlr_screencopy_frame_v1_add_listener(frame, &frame_listener, NULL);
}

/* The copies that wait, as one: the last has all, but not all the damage. */
static void
send_copies(void)
{
	struct shot	*c = &shots[first], *l;
	uint32_t	 area;

	if (nready == 2) {
		l = &shots[!first];
		l->x1 = MIN(l->x1, c->x1);
		l->y1 = MIN(l->y1, c->y1);
		l->x2 = MAX(l->x2, c->x2);
		l->y2 = MAX(l->y2, c->y2);
		c = l;
	}
	area = whole ? fw * fh : c->x2 > c->x1 && c->y2 > c->y1 ?
	    (c->x2 - c->x1) * (c->y2 - c->y1) : 0;
	diff(c);
	first = (first + nready) % 2;
	nready = 0;
	send_tiles(area, true);
}

/*
 * A part of the lossy tiles again, lossless.  It is small, for a new copy
 * waits behind it; its size follows the time that the last one took.
 */
static void
sharpen(void)
{
	uint32_t	tiles, i, area = 0;
	uint64_t	t0 = now_us(), us;

	tiles = ACROSS(fw) * ACROSS(fh);
	memset(dirty, 0, tiles);
	for (i = 0; i < tiles && area < part; i++)
		if (lossy[i]) {
			dirty[i] = 1;
			area += TILE * TILE;
		}
	if (area == 0)
		return;
	send_tiles(0, false);
	us = now_us() - t0 + link_us(&lk, out_len);
	if (us > SHARPEN_US)
		part = MAX(part / 2, SHARPEN_MIN);
	else if (us < SHARPEN_US / 2 && area >= part)
		part = MIN(part * 2, SHARPEN_MAX);
}

/*
 * The next step, if there is one: a copy, or lossless tiles in a quiet.
 * The next copy is asked for before this one is encoded, so the output
 * does not wait for the encoder; on a slow link it would only grow old.
 */
static void
pump(void)
{
	if (client == NULL || out_len != 0)
		return;
	if (frame == NULL && nready == 1 && link_wide(&lk, now_us()))
		ask_frame();
	if (nready != 0 && (frame == NULL || asked) &&
	    link_open(&lk, now_us())) {
		(void)wl_display_flush(dpy);	/* the request, now */
		send_copies();
		if (out_len != 0)
			return;
	}
	if (frame == NULL && nready == 0 && link_open(&lk, now_us()))
		ask_frame();
	/* Not before its first copy: prev is what the last browser saw. */
	if (!whole && link_quiet(&lk, now_us()) >= SHARPEN_MS * 1000 &&
	    link_open(&lk, now_us()))
		sharpen();
}

/* --- The size of the output ---------------------------------------------- */

static void	resize(void);

static void
resize_done(int ok)
{
	if (ok == 1)
		printf("resized to %ux%u\n", try_w, try_h);
	else if (ok == 0)
		warnx("the compositor refused %ux%u", try_w, try_h);
	else
		try_w = try_h = 0;	/* again, at the outputs' next done */
	resize();
}

/*
 * The output shown takes the size the page asks, one configuration at a
 * time.  A headless one alone: a monitor's mode is its owner's.
 */
static void
resize(void)
{
	uint32_t	w = ask_w, h = ask_h;

	if (w == 0 || strncmp(out_name, "HEADLESS-", 9) != 0 ||
	    (w == try_w && h == try_h) ||
	    !outputs_set(out_name, w, h, resize_done))
		return;
	try_w = w;
	try_h = h;
}

static void	become(const char *, const char *);

/* A desktop that went back to its monitors ends this. */
static void
remote_told(bool ok)
{
	if (!attached)
		return;
	if (!ok)
		giving = false;
	if (remote.remote)
		return;
	if (giving) {
		become("away", remote.lock ? "back" : "open");
		return;
	}
	printf("detached: the desktop is back on the monitors\n");
	running = 0;
}

static void
output_geometry(void *d, struct wl_output *o, int32_t x, int32_t y,
    int32_t mmw, int32_t mmh, int32_t sub, const char *make, const char *model,
    int32_t t)
{
}

static void
output_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w,
    int32_t h, int32_t r)
{
}

static void
output_done(void *d, struct wl_output *o)
{
}

static void
output_scale(void *d, struct wl_output *o, int32_t s)
{
}

/*
 * The first one; of a desktop that moved, the virtual one.  A monitor can
 * be there too: lit for the lock, or one that does not go off.
 */
static void
output_name(void *d, struct wl_output *o, const char *name)
{
	if (output != NULL ||
	    (attached && strcmp(name, remote.output) != 0)) {
		wl_output_destroy(o);
		return;
	}
	output = o;
	(void)snprintf(out_name, sizeof(out_name), "%s", name);
}

static void
output_description(void *d, struct wl_output *o, const char *s)
{
}

static const struct wl_output_listener output_listener = {
	.geometry = output_geometry,
	.mode = output_mode,
	.done = output_done,
	.scale = output_scale,
	.name = output_name,
	.description = output_description,
};

/* --- The page's text ----------------------------------------------------- */

/* Text the page gave, one copy for each selection that offers it. */
struct clip {
	size_t	len;
	uint8_t	text[];
};

/*
 * A client pastes.  The pipe is made to hold it all, so a reader that
 * stops does not stop the console.
 */
static void
clip_send(void *d, struct zwlr_data_control_source_v1 *src, const char *mime,
    int32_t fd)
{
	struct clip	*c = d;

	if (c->len > PIPE_BUF)
		(void)fcntl(fd, F_SETPIPE_SZ, CLIP_MAX);
	(void)fcntl(fd, F_SETFL, O_NONBLOCK);
	if (write(fd, c->text, c->len) != (ssize_t)c->len)
		warnx("a paste of %zu bytes was cut short", c->len);
	close(fd);
}

static void
clip_cancelled(void *d, struct zwlr_data_control_source_v1 *src)
{
	zwlr_data_control_source_v1_destroy(src);
	free(d);
}

static const struct zwlr_data_control_source_v1_listener clip_listener = {
	.send = clip_send,
	.cancelled = clip_cancelled,
};

static struct zwlr_data_control_source_v1 *
clip_source(const uint8_t *p, size_t len)
{
	static const char	*mime[] = { "text/plain;charset=utf-8",
	    "text/plain", "UTF8_STRING", "TEXT", "STRING" };
	struct zwlr_data_control_source_v1	*src;
	struct clip				*c;
	size_t					 i;

	if ((c = malloc(sizeof(*c) + len)) == NULL)
		err(1, "malloc");
	c->len = len;
	memcpy(c->text, p, len);
	src = zwlr_data_control_manager_v1_create_data_source(clip_mgr);
	zwlr_data_control_source_v1_add_listener(src, &clip_listener, c);
	for (i = 0; i < sizeof(mime) / sizeof(mime[0]); i++)
		zwlr_data_control_source_v1_offer(src, mime[i]);
	zwlr_data_control_source_v1_offer(src, CLIP_OURS);
	return (src);
}

/* The desktop's clipboard and its selection are the page's text. */
static void
clip_set(const uint8_t *p, size_t len)
{
	if (clip_dev == NULL || len == 0)
		return;
	zwlr_data_control_device_v1_set_selection(clip_dev,
	    clip_source(p, len));
	zwlr_data_control_device_v1_set_primary_selection(clip_dev,
	    clip_source(p, len));
	if (verbose)
		printf("text %zu bytes\n", len);
}

/* An offer's best text type. */
struct offer {
	const char	*mime;		/* NULL: no text */
	bool		 ours;		/* the page's own text */
};

static void
offer_mime(void *d, struct zwlr_data_control_offer_v1 *o, const char *mime)
{
	static const char	*good[] = { "text/plain;charset=utf-8",
	    "UTF8_STRING", "text/plain" };
	struct offer		*of = d;
	size_t			 i;

	if (strcmp(mime, CLIP_OURS) == 0)
		of->ours = true;
	for (i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
		if (of->mime == good[i])
			return;		/* it has a better one */
		if (strcasecmp(mime, good[i]) == 0) {
			of->mime = good[i];
			return;
		}
	}
}

static const struct zwlr_data_control_offer_v1_listener offer_listener = {
	.offer = offer_mime,
};

static void
clip_offer(void *d, struct zwlr_data_control_device_v1 *dev,
    struct zwlr_data_control_offer_v1 *o)
{
	struct offer	*of;

	if ((of = calloc(1, sizeof(*of))) == NULL)
		err(1, "calloc");
	zwlr_data_control_offer_v1_add_listener(o, &offer_listener, of);
}

/*
 * New text on the desktop, copied or only selected: read it for the page.
 * Its owner writes it to a pipe, in its own time.  A newer text ends the
 * read of an older one.
 */
static void
clip_selection(void *d, struct zwlr_data_control_device_v1 *dev,
    struct zwlr_data_control_offer_v1 *o)
{
	lws_sock_file_fd_type	 fd;
	struct offer		*of;
	int			 p[2];

	if (o == NULL)
		return;
	of = zwlr_data_control_offer_v1_get_user_data(o);
	if (client != NULL && of->mime != NULL && !of->ours) {
		if (pipe2(p, O_CLOEXEC) == -1)
			err(1, "pipe2");
		(void)fcntl(p[0], F_SETFL, O_NONBLOCK);
		zwlr_data_control_offer_v1_receive(o, of->mime, p[1]);
		close(p[1]);
		if (clip_wsi != NULL)
			lws_wsi_close(clip_wsi, LWS_TO_KILL_ASYNC);
		clip_len = 0;
		fd.filefd = p[0];
		clip_wsi = lws_adopt_descriptor_vhost(
		    lws_get_vhost_by_name(lctx, "default"),
		    LWS_ADOPT_RAW_FILE_DESC, fd, "clip", NULL);
		if (clip_wsi == NULL)
			warnx("cannot read the desktop's text");
	}
	zwlr_data_control_offer_v1_destroy(o);
	free(of);
}

/* The desktop's text comes; at its end, it goes to the page. */
static int
callback_clip(struct lws *wsi, enum lws_callback_reasons reason, void *user,
    void *in, size_t len)
{
	uint8_t	*p = clip_buf + LWS_PRE + 1;
	ssize_t	 n;

	if (reason != LWS_CALLBACK_RAW_RX_FILE &&
	    reason != LWS_CALLBACK_RAW_CLOSE_FILE)
		return (0);
	if (wsi != clip_wsi)
		return (-1);		/* a newer text is read */
	/* One byte of room more than the most: it shows what is too long. */
	while ((n = read(lws_get_socket_fd(wsi), p + clip_len,
	    CLIP_MAX + 1 - clip_len)) > 0)
		clip_len += (size_t)n;
	if (n == -1 && (errno == EAGAIN || errno == EINTR) &&
	    reason == LWS_CALLBACK_RAW_RX_FILE)
		return (0);
	clip_wsi = NULL;
	if (clip_len > CLIP_MAX)
		warnx("the desktop's text is too long for the page");
	else if (n == 0 && clip_len != 0 && client != NULL) {
		if (verbose)
			printf("text out %zu bytes\n", clip_len);
		clip_buf[LWS_PRE] = MSG_TEXT;
		text_out = clip_len + 1;
		memcpy(text_buf + LWS_PRE, clip_buf + LWS_PRE, text_out);
		lws_callback_on_writable(client);
	}
	return (-1);
}

static void
clip_finished(void *d, struct zwlr_data_control_device_v1 *dev)
{
	zwlr_data_control_device_v1_destroy(dev);
	clip_dev = NULL;
}

static const struct zwlr_data_control_device_v1_listener clip_dev_listener = {
	.data_offer = clip_offer,
	.selection = clip_selection,
	.finished = clip_finished,
	.primary_selection = clip_selection,
};

/* --- The menu ------------------------------------------------------------ */

/*
 * The menu goes to another desktop by an exec of this program: it keeps
 * the port or the socket, and the token, and the page connects again.
 * With no desktop, after one was given back, ended, or taken, "away"
 * serves the menu alone.
 *
 * The page is not trusted with the lock: whoever sits at the browser can
 * send what they want.  While the desktop is locked, menu_do refuses all
 * that would give them another.  With no desktop, nobody has typed a
 * password: what is asked for from there locks first (-l), whatever
 * attach_lock says.
 */
static void
become(const char *verb, const char *arg)
{
	static char	 name[64];

	if (arg != NULL)	/* it may be of a list that changes */
		(void)snprintf(name, sizeof(name), "%.63s", arg);
	next_verb = verb;
	next_arg = arg != NULL ? name : NULL;
}

static __attribute__((noreturn)) void
go_on(void)
{
	char		 fdarg[16], num[16], sock[16];
	const char	*argv[20];
	int		 n = 0, tfd, sfd = -1;
	bool		 none = dpy == NULL;

	/* The port stays ours: another user's program could take it. */
	if (listen_fd != -1 && (sfd = dup(listen_fd)) == -1)
		err(1, "dup");
	lws_context_destroy(lctx);
	if (dpy != NULL)
		wl_display_disconnect(dpy);
	if (sock_path[0] != '\0')
		(void)unlink(sock_path);
	if (close_range(3, ~0U, CLOSE_RANGE_CLOEXEC) == -1 ||
	    (sfd != -1 && fcntl(sfd, F_SETFD, 0) == -1) ||
	    (tfd = memfd_create("token", 0)) == -1 ||
	    pwrite(tfd, token, TOKEN_LEN, 0) != TOKEN_LEN)
		err(1, "the token");
	(void)snprintf(fdarg, sizeof(fdarg), "%d", tfd);
	(void)snprintf(num, sizeof(num), "%d", port);
	argv[n++] = "swm-console";
	argv[n++] = "-c";
	argv[n++] = fdarg;
	argv[n++] = "-p";
	argv[n++] = num;
	if (sfd != -1) {
		(void)snprintf(sock, sizeof(sock), "%d", sfd);
		argv[n++] = "-s";
		argv[n++] = sock;
	} else
		argv[n++] = "-u";
	if (verbose)
		argv[n++] = "-v";
	if (none && strcmp(next_verb, "away") != 0)
		argv[n++] = "-l";
	argv[n++] = next_verb;
	if (next_arg != NULL)
		argv[n++] = next_arg;
	if (strcmp(next_verb, "away") == 0)
		argv[n++] = desk != NULL ? desk : "the new desktop";
	argv[n] = NULL;
	execv("/proc/self/exe", (char *const *)(uintptr_t)argv);
	_exit(1);
}

/* What the menu asked for did not start: the page keeps its menu. */
static void
start_failed(void)
{
	if (started || stopped || !running)
		return;
	started = true;
	become("away", "failed");
	go_on();
}

/* A line for each fact: a word, a tab, and its value. */
static void
menu_tell(void)
{
	static char		 host[65];
	const struct head	*h;
	const struct passwd	*user;
	char			*p = (char *)menu_buf + LWS_PRE;
	size_t			 i, n, size = sizeof(menu_buf) - LWS_PRE;
	bool			 monitor = false;

	if (client == NULL || next_verb != NULL || desk == NULL ||
	    (dpy != NULL && !attached))
		return;
	if (host[0] == '\0' && gethostname(host, sizeof(host) - 1) == -1)
		(void)snprintf(host, sizeof(host), "?");
	for (i = 0; (h = outputs_get(i)) != NULL; i++)
		if (strcmp(h->name, remote.output) != 0)
			monitor = true;
	user = getpwuid(getuid());
	p[0] = MSG_MENU;
	n = 1 + (size_t)snprintf(p + 1, size - 1, "who\t%s@%s\ndesk\t%s\n"
	    "away\t%s\nlocked\t%d\nmonitor\t%d\nwindows\t%u\n"
	    "lock\t%d\nold\t%d\n",
	    user != NULL ? user->pw_name : "?", host, desk,
	    away != NULL ? away : "", remote.locked, monitor, remote.windows,
	    remote.lock, remote.old);
	for (i = 0; i < ndesks && n < size; i++)
		n += (size_t)snprintf(p + n, size - n, "is\t%s\n", desks[i]);
	menu_out = MIN(n, size - 1);
	lws_callback_on_writable(client);
}

/* "ls" of this program: a desktop that hangs must not stop this one. */
static void
menu_ask(void)
{
	lws_sock_file_fd_type	 fd;
	int			 p[2], null;

	if (dpy != NULL)
		remote_count();
	if (ls_wsi != NULL)
		return;
	/* With no ls out, those that ended are desktops of "new". */
	while (waitpid(-1, NULL, WNOHANG) > 0)
		;
	if (pipe2(p, O_CLOEXEC) == -1)
		err(1, "pipe2");
	if ((ls_pid = fork()) == -1)
		err(1, "fork");
	if (ls_pid == 0) {
		if ((null = open("/dev/null", O_RDWR)) == -1 ||
		    dup2(null, 0) == -1 || dup2(p[1], 1) == -1 ||
		    dup2(null, 2) == -1)
			_exit(127);
		execl("/proc/self/exe", "swm-console", "ls", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	(void)fcntl(p[0], F_SETFL, O_NONBLOCK);
	ls_len = 0;
	fd.filefd = p[0];
	ls_wsi = lws_adopt_descriptor_vhost(lws_get_vhost_by_name(lctx,
	    "default"), LWS_ADOPT_RAW_FILE_DESC, fd, "ls", NULL);
	if (ls_wsi == NULL)
		errx(1, "cannot read the desktops");
}

static int
callback_ls(struct lws *wsi, enum lws_callback_reasons reason, void *user,
    void *in, size_t len)
{
	ssize_t	 n;
	char	*s, *nl;

	if ((reason != LWS_CALLBACK_RAW_RX_FILE &&
	    reason != LWS_CALLBACK_RAW_CLOSE_FILE) || wsi != ls_wsi)
		return (0);
	while ((n = read(lws_get_socket_fd(wsi), ls_buf + ls_len,
	    sizeof(ls_buf) - 1 - ls_len)) > 0)
		ls_len += (size_t)n;
	if (n == -1 && (errno == EAGAIN || errno == EINTR) &&
	    reason == LWS_CALLBACK_RAW_RX_FILE)
		return (0);
	ls_wsi = NULL;
	(void)kill(ls_pid, SIGKILL);	/* it has said all, or we go */
	(void)waitpid(ls_pid, NULL, 0);
	ls_buf[ls_len] = '\0';
	ndesks = 0;
	for (s = ls_buf; (nl = strchr(s, '\n')) != NULL &&
	    ndesks < MAX_DESKS; s = nl + 1) {
		*nl = '\0';
		s[strcspn(s, ":")] = '\0';
		(void)snprintf(desks[ndesks++], sizeof(desks[0]), "%.63s", s);
	}
	menu_tell();
	return (-1);
}

/*
 * menu		what it shows, now
 * lock		the desktop, where it is
 * back		to its monitors
 * end		it, and its programs
 * new		another, with no monitor
 * go NAME	to one that the menu showed
 */
static void
menu_do(const uint8_t *p, size_t len)
{
	char	cmd[80];
	size_t	i;

	if (len >= sizeof(cmd) || (dpy != NULL && !attached))
		return;
	memcpy(cmd, p, len);
	cmd[len] = '\0';
	if (strcmp(cmd, "menu") == 0) {
		menu_ask();
		return;
	}
	if (dpy != NULL) {
		if (strcmp(cmd, "lock") == 0) {
			remote_lock();
			return;
		}
		if (strcmp(cmd, "back") == 0) {
			giving = true;
			remote_move(false);
			return;
		}
		if (remote.locked) {
			warnx("the menu: refused, the desktop is locked");
			return;
		}
		if (strcmp(cmd, "end") == 0) {
			ending = true;
			remote_quit();
			return;
		}
	}
	if (strcmp(cmd, "new") == 0)
		become("new", NULL);
	else if (strncmp(cmd, "go ", 3) == 0)
		for (i = 0; i < ndesks; i++)
			if (strcmp(cmd + 3, desks[i]) == 0)
				become("attach", desks[i]);
}

static void
menu_told(void)
{
	if (remote.taken && attached) {
		printf("another program has the desktop now\n");
		become("away", "taken");
	}
	menu_tell();
}

/* --- Input --------------------------------------------------------------- */

static uint32_t
ms(void)
{
	return ((uint32_t)(now_us() / 1000));
}

static void
key(uint32_t code, bool down)
{
	if (code == 0 || code >= MAX_KEY || held[code] == down)
		return;
	held[code] = down;
	zwp_virtual_keyboard_v1_key(kbd, ms(), code, down ?
	    WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
	xkb_state_update_key(xkb, code + 8, down ? XKB_KEY_DOWN : XKB_KEY_UP);
	zwp_virtual_keyboard_v1_modifiers(kbd,
	    xkb_state_serialize_mods(xkb, XKB_STATE_MODS_DEPRESSED),
	    xkb_state_serialize_mods(xkb, XKB_STATE_MODS_LATCHED),
	    xkb_state_serialize_mods(xkb, XKB_STATE_MODS_LOCKED),
	    xkb_state_serialize_layout(xkb, XKB_STATE_LAYOUT_EFFECTIVE));
}

static void
keys_up(void)
{
	uint32_t	i;

	for (i = 0; i < MAX_KEY; i++)
		key(i, false);
}

/*
 * One browser message, a type byte and, but for 'c' and 'u', two
 * little-endian 16-bit values:
 * 'a' seq lo, hi	painted
 * 'k' code, down	a key, an evdev code
 * 'm' x, y		the pointer, of 65535
 * 'b' button, down	a pointer button, 0 to 2
 * 'w' axis, delta	the wheel, pixels, signed
 * 's' w, h		the page's size in its device's pixels
 * 'v' on, lost	whether the page decodes H.264; the next frame of it is
 *			a key frame.  lost: a frame was not shown
 * 'c' text		the page's clipboard, UTF-8
 * 'u'			every key up: the page lost the focus
 * 'd' command		the menu's: see menu_do
 */
static void
input(const uint8_t *p, size_t len)
{
	static const uint32_t	btn[] = { 0x110, 0x112, 0x111 };
	uint32_t		a, b;

	if (len > 1 && p[0] == 'd') {
		menu_do(p + 1, len - 1);
		return;
	}
	if (dpy == NULL)		/* no desktop: the menu alone */
		return;
	if (len == 1 && p[0] == 'u') {
		keys_up();
		return;
	}
	if (len > 1 && p[0] == 'c') {
		clip_set(p + 1, len - 1);
		return;
	}
	if (len != 5)
		return;
	a = (uint32_t)(p[1] | p[2] << 8);
	b = (uint32_t)(p[3] | p[4] << 8);
	switch (p[0]) {
	case 'a':
		if (!link_painted(&lk, now_us(), a | b << 16))
			return;
		if (verbose)
			printf("painted %u rate %llu trip %llu out %u\n",
			    lk.acked, (unsigned long long)lk.rate,
			    (unsigned long long)lk.trip, lk.seq - lk.acked);
		/* A quiet wakes the loop: pump sharpens what was lossy. */
		lws_set_timer_usecs(client, (SHARPEN_MS + 10) * 1000);
		return;
	case 's':
		ask_w = MAX(MIN_WIDTH, MIN(a, MAX_ASK));
		ask_h = MAX(MIN_HEIGHT, MIN(b, MAX_ASK));
		resize();
		return;
	case 'v':
		video_ok = a != 0;
		video_key = true;
		/* Which tiles it lacks is not known: all, at the next quiet. */
		if (b != 0 && lossy != NULL)
			memset(lossy, 1, (size_t)ACROSS(fw) * ACROSS(fh));
		link_wait(&lk, now_us());
		lws_set_timer_usecs(client, (SHARPEN_MS + 10) * 1000);
		return;
	case 'k':
		key(a, b != 0);
		return;
	case 'm':
		zwlr_virtual_pointer_v1_motion_absolute(ptr, ms(), a, b,
		    65535, 65535);
		break;
	case 'b':
		if (a > 2)
			return;
		zwlr_virtual_pointer_v1_button(ptr, ms(), btn[a], b != 0);
		break;
	case 'w':
		/* A small move is a touchpad's, and no notch of a wheel. */
		if ((int16_t)b > -NOTCH && (int16_t)b < NOTCH) {
			if (b == 0)
				return;
			zwlr_virtual_pointer_v1_axis_source(ptr,
			    WL_POINTER_AXIS_SOURCE_CONTINUOUS);
			zwlr_virtual_pointer_v1_axis(ptr, ms(), a != 0,
			    wl_fixed_from_int((int16_t)b));
			break;
		}
		zwlr_virtual_pointer_v1_axis_source(ptr,
		    WL_POINTER_AXIS_SOURCE_WHEEL);
		zwlr_virtual_pointer_v1_axis_discrete(ptr, ms(), a != 0,
		    wl_fixed_from_int((int16_t)b), (int16_t)b > 0 ? 1 : -1);
		break;
	default:
		return;
	}
	zwlr_virtual_pointer_v1_frame(ptr);
}

static void
make_input(void)
{
	struct xkb_rule_names	 names = { .layout = "us" };
	struct xkb_context	*xc;
	struct xkb_keymap	*map;
	char			*km;
	size_t			 len;
	int			 fd;

	if ((xc = xkb_context_new(XKB_CONTEXT_NO_FLAGS)) == NULL ||
	    (map = xkb_keymap_new_from_names(xc, &names,
	    XKB_KEYMAP_COMPILE_NO_FLAGS)) == NULL ||
	    (xkb = xkb_state_new(map)) == NULL ||
	    (km = xkb_keymap_get_as_string(map,
	    XKB_KEYMAP_FORMAT_TEXT_V1)) == NULL)
		errx(1, "no keymap");
	len = strlen(km) + 1;
	if ((fd = memfd_create("keymap", MFD_CLOEXEC)) == -1 ||
	    write(fd, km, len) != (ssize_t)len)
		err(1, "keymap");
	free(km);
	keymap_fd = fd;
	keymap_len = (uint32_t)len;
}

/* The browser's keyboard and pointer, there as long as it is. */
static void
input_on(void)
{
	kbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(kbd_mgr,
	    seat);
	zwp_virtual_keyboard_v1_keymap(kbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,
	    keymap_fd, keymap_len);
	ptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(ptr_mgr,
	    seat);
}

static void
input_off(void)
{
	keys_up();
	zwp_virtual_keyboard_v1_destroy(kbd);
	zwlr_virtual_pointer_v1_destroy(ptr);
	kbd = NULL;
	ptr = NULL;
}

/* --- The browser --------------------------------------------------------- */

/* The page of this server alone, with the token, may open the socket. */
static bool
allowed(struct lws *wsi)
{
	static const char	*names[] = { "localhost", "127.0.0.1" };
	char			 host[64], origin[80], got[TOKEN_LEN + 8];
	char			 want[80];
	volatile uint8_t	 d = 0;
	size_t			 i;

	if (lws_hdr_copy(wsi, host, sizeof(host), WSI_TOKEN_HOST) <= 0 ||
	    lws_hdr_copy(wsi, origin, sizeof(origin), WSI_TOKEN_ORIGIN) <= 0)
		return (false);
	for (i = 0; i < 2; i++) {
		(void)snprintf(want, sizeof(want), "%s:%d", names[i], port);
		if (strcmp(host, want) == 0)
			break;
	}
	if (i == 2 || strncmp(origin, "http://", 7) != 0 ||
	    strcmp(origin + 7, host) != 0)
		return (false);
	if (lws_get_urlarg_by_name_safe(wsi, "t", got, sizeof(got)) !=
	    TOKEN_LEN)
		return (false);
	for (i = 0; i < TOKEN_LEN; i++)
		d |= (uint8_t)(got[i] ^ token[i]);
	return (d == 0);
}

static int
callback_http(struct lws *wsi, enum lws_callback_reasons reason, void *user,
    void *in, size_t len)
{
	if (reason == LWS_CALLBACK_HTTP_CONFIRM_UPGRADE && !allowed(wsi)) {
		warnx("WebSocket refused");
		return (-1);
	}
	return (0);
}

static int
callback_screen(struct lws *wsi, enum lws_callback_reasons reason, void *user,
    void *in, size_t len)
{
	switch (reason) {
	case LWS_CALLBACK_ESTABLISHED:
		if (client != NULL)
			return (-1);
		client = wsi;
		if (dpy == NULL) {
			menu_ask();
			break;
		}
		input_on();
		remote_watch(true);
		menu_tell();
		whole = true;
		link_reset(&lk);
		video_ok = false;
		video_free();
		out_len = 0;
		nready = 0;
		if (frame != NULL) {
			zwlr_screencopy_frame_v1_destroy(frame);
			frame = NULL;
		}
		printf("browser on\n");
		break;
	case LWS_CALLBACK_RECEIVE:
		if (wsi != client)
			break;
		if (lws_is_first_fragment(wsi))
			in_len = 0;
		if (len > sizeof(in_buf) - in_len) {
			warnx("a message of the page is too long");
			return (-1);
		}
		memcpy(in_buf + in_len, in, len);
		in_len += len;
		if (lws_is_final_fragment(wsi) &&
		    lws_remaining_packet_payload(wsi) == 0)
			input(in_buf, in_len);
		break;
	case LWS_CALLBACK_SERVER_WRITEABLE:
		if (wsi != client)
			break;
		if (out_sent) {		/* the last of it is out now */
			out_sent = false;
			out_len = 0;
		}
		if (menu_out != 0) {
			if (lws_write(wsi, menu_buf + LWS_PRE, menu_out,
			    LWS_WRITE_BINARY) < 0)
				return (-1);
			menu_out = 0;
			if (text_out != 0 || out_len != 0)
				lws_callback_on_writable(wsi);
			break;
		}
		if (text_out != 0) {
			if (lws_write(wsi, text_buf + LWS_PRE, text_out,
			    LWS_WRITE_BINARY) < 0)
				return (-1);
			text_out = 0;
			if (out_len != 0)
				lws_callback_on_writable(wsi);
			break;
		}
		if (out_len == 0)
			break;
		if (lws_write(wsi, out + LWS_PRE, out_len,
		    LWS_WRITE_BINARY) < 0)
			return (-1);
		/* pump must not encode while a part of this one waits. */
		if (lws_partial_buffered(wsi)) {
			out_sent = true;
			lws_callback_on_writable(wsi);
		} else
			out_len = 0;
		break;
	case LWS_CALLBACK_CLOSED:
		if (wsi != client)
			break;
		client = NULL;
		out_len = text_out = menu_out = 0;
		out_sent = false;
		if (dpy == NULL)
			break;
		input_off();
		remote_watch(false);
		printf("browser off\n");
		break;
	default:
		break;
	}
	return (0);
}

/* The connection to the desktop ended, or broke. */
static void
desk_gone(void)
{
	if (ending) {
		become("away", "ended");
		return;
	}
	warnx("compositor gone");
	broken = wl_display_get_error(dpy) == EPROTO;
}

/* The Wayland socket has events. */
static int
callback_wl(struct lws *wsi, enum lws_callback_reasons reason, void *user,
    void *in, size_t len)
{
	if (reason == LWS_CALLBACK_RAW_RX_FILE &&
	    wl_display_dispatch(dpy) == -1) {
		desk_gone();
		running = 0;
	}
	return (0);
}

/* connect's leash: it says nothing, and ends when connect does. */
static int
callback_leash(struct lws *wsi, enum lws_callback_reasons reason, void *user,
    void *in, size_t len)
{
	char	buf[64];
	ssize_t	n;

	if (reason != LWS_CALLBACK_RAW_RX_FILE &&
	    reason != LWS_CALLBACK_RAW_CLOSE_FILE)
		return (0);
	if (reason == LWS_CALLBACK_RAW_RX_FILE) {
		n = read(STDIN_FILENO, buf, sizeof(buf));
		if (n > 0 || (n == -1 && (errno == EINTR || errno == EAGAIN)))
			return (0);
	}
	running = 0;
	return (reason == LWS_CALLBACK_RAW_RX_FILE ? -1 : 0);
}

static const struct lws_protocols protocols[] = {
	{ .name = "http", .callback = callback_http },
	{ .name = "screen", .callback = callback_screen,
	  .rx_buffer_size = 4096, .tx_packet_size = 1 << 20 },
	{ .name = "wl", .callback = callback_wl },
	{ .name = "clip", .callback = callback_clip },
	{ .name = "leash", .callback = callback_leash },
	{ .name = "ls", .callback = callback_ls },
	{ .name = NULL }
};

/* --- main ---------------------------------------------------------------- */

static void
global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
    uint32_t ver)
{
	if (strcmp(iface, wl_shm_interface.name) == 0)
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (strcmp(iface, wl_seat_interface.name) == 0 && seat == NULL)
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	else if (strcmp(iface, wl_output_interface.name) == 0 &&
	    output == NULL && ver >= 4)
		wl_output_add_listener(wl_registry_bind(r, name,
		    &wl_output_interface, 4), &output_listener, NULL);
	else if (strcmp(iface, zwlr_output_manager_v1_interface.name) ==
	    0)
		outputs_bind(r, name, resize);
	else if (strcmp(iface, swm_remote_v1_interface.name) == 0)
		remote_bind(r, name, ver, remote_told);
	else if (strcmp(iface, zwlr_screencopy_manager_v1_interface.name) ==
	    0 && ver >= 3)
		copy_mgr = wl_registry_bind(r, name,
		    &zwlr_screencopy_manager_v1_interface, 3);
	else if (strcmp(iface, zwlr_data_control_manager_v1_interface.name) ==
	    0 && ver >= 2)
		clip_mgr = wl_registry_bind(r, name,
		    &zwlr_data_control_manager_v1_interface, 2);
	else if (strcmp(iface,
	    zwp_virtual_keyboard_manager_v1_interface.name) == 0)
		kbd_mgr = wl_registry_bind(r, name,
		    &zwp_virtual_keyboard_manager_v1_interface, 1);
	else if (strcmp(iface,
	    zwlr_virtual_pointer_manager_v1_interface.name) == 0)
		ptr_mgr = wl_registry_bind(r, name,
		    &zwlr_virtual_pointer_manager_v1_interface, 1);
}

static void
global_remove(void *d, struct wl_registry *r, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = {
	.global = global,
	.global_remove = global_remove,
};

static void
on_signal(int sig)
{
	stopped = 1;
	running = 0;
	if (lctx != NULL)
		lws_cancel_service(lctx);
}

static pid_t	sock_pid;

static void
sock_clean(void)
{
	if (getpid() == sock_pid)	/* not a child before its exec */
		(void)unlink(sock_path);
}

/* The socket's place: a directory that is this user's alone. */
static void
sock_place(void)
{
	const char	*rd = desk_own_dir();

	sock_pid = getpid();
	if ((size_t)snprintf(sock_path, sizeof(sock_path),
	    "%s/swm-console.%d.sock", rd, (int)sock_pid) >= sizeof(sock_path))
		errx(1, "%s: too long for a socket", rd);
	if (atexit(sock_clean) != 0)
		err(1, "atexit");
}

/* 127.0.0.1 alone, which the URL names. */
static int
port_listen(void)
{
	struct sockaddr_in	sa;
	int			s, one = 1;

	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sa.sin_port = htons((uint16_t)port);
	if ((s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK,
	    0)) == -1)
		err(1, "socket");
	(void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) == -1 ||
	    listen(s, 16) == -1)
		err(1, "cannot listen on port %d", port);
	return (s);
}

static void
usage(void)
{
	fprintf(stderr, "usage: swm-console [-v] [-p port]\n"
	    "       swm-console [-uv] [-p port] new [argument ...]\n"
	    "       swm-console [-uv] [-p port] attach [desktop]\n"
	    "       swm-console [-v] [-p port] connect [user@]host "
	    "[attach [desktop] |\n"
	    "           new [argument ...]]\n"
	    "       swm-console detach [desktop]\n"
	    "       swm-console ls\n");
	exit(1);
}

int
main(int argc, char **argv)
{
	struct lws_context_creation_info	 info;
	static struct lws_http_mount		 mount = {
		.mountpoint = "/",
		.mountpoint_len = 1,
		.def = "console.html",
		.origin_protocol = LWSMPRO_FILE,
	};
	lws_sock_file_fd_type	 fd;
	uint8_t			 rnd[TOKEN_LEN / 2];
	char			 www[PATH_MAX], *slash;
	size_t			 i;
	bool			 begin_locked = false;
	int			 token_fd = -1;
	bool			 private = false;
	mode_t			 mask = 0;
	int			 ch;

	/* The first operand ends the options: new's are swm-wl's. */
	while ((ch = getopt(argc, argv, "+c:lp:s:uv")) != -1)
		switch (ch) {
		case 'c':		/* go_on's, as -l and -s are */
			token_fd = atoi(optarg);
			break;
		case 's':
			listen_fd = atoi(optarg);
			break;
		case 'l':
			begin_locked = true;
			break;
		case 'p':
			port = atoi(optarg);
			if (port < 1 || port > 65535)
				errx(1, "invalid port: %s", optarg);
			break;
		case 'u':
			private = true;
			break;
		case 'v':
			verbose = true;
			break;
		default:
			usage();
		}
	argc -= optind;
	argv += optind;
	setvbuf(stdout, NULL, _IOLBF, 0);

	if (argc > 0 && strcmp(argv[0], "connect") == 0) {
		if (argc < 2 || private || (argc > 2 &&
		    strcmp(argv[2], "new") != 0 &&
		    (strcmp(argv[2], "attach") != 0 || argc > 4)))
			usage();
		return (connect_to(argv + 1, port, verbose));
	}
	if (port == 0)
		port = 8090;
	if (argc > 0 && strcmp(argv[0], "ls") == 0) {
		if (argc > 1)
			usage();
		return (desk_list());
	}
	if (argc > 0 && strcmp(argv[0], "detach") == 0) {
		if (argc > 2)
			usage();
		desk_detach(desk_pick(argv[1]));
		return (0);
	}
	if (token_fd != -1 && argc == 3 && strcmp(argv[0], "away") == 0) {
		away = argv[1];
		desk = argv[2];
	} else if (argc > 0 && strcmp(argv[0], "new") != 0 &&
	    (strcmp(argv[0], "attach") != 0 || argc > 2))
		usage();

	if (token_fd != -1) {
		if (pread(token_fd, token, TOKEN_LEN, 0) != TOKEN_LEN)
			errx(1, "-c: no token");
		close(token_fd);
	} else {
		if (getrandom(rnd, sizeof(rnd), 0) != sizeof(rnd))
			err(1, "getrandom");
		for (i = 0; i < sizeof(rnd); i++)
			(void)snprintf(token + i * 2, 3, "%02x", rnd[i]);
	}

	memset(www, 0, sizeof(www));
	if (readlink("/proc/self/exe", www, sizeof(www) - 1) <= 0 ||
	    (slash = strrchr(www, '/')) == NULL)
		err(1, "readlink");
	(void)snprintf(slash + 1, sizeof(www) - (size_t)(slash + 1 - www),
	    "www");
	mount.origin = www;

	signal(SIGPIPE, SIG_IGN);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	lws_set_log_level(LLL_ERR | LLL_WARN, NULL);
	memset(&info, 0, sizeof(info));
	if (private) {
		sock_place();
		info.options = LWS_SERVER_OPTION_UNIX_SOCK;
		info.iface = sock_path;
		mask = umask(077);
	} else {
		if (listen_fd == -1)
			listen_fd = port_listen();
		else
			(void)fcntl(listen_fd, F_SETFD, FD_CLOEXEC);
		if ((info.vh_listen_sockfd = dup(listen_fd)) == -1)
			err(1, "dup");
		info.port = port;
	}
	info.protocols = protocols;
	info.mounts = &mount;
	lctx = lws_create_context(&info);
	if (private)
		(void)umask(mask);
	if (lctx == NULL) {
		if (private)
			errx(1, "cannot listen on %s", sock_path);
		errx(1, "cannot serve port %d", port);
	}
	if (token_fd != -1 && away == NULL && atexit(start_failed) != 0)
		err(1, "atexit");

	if (private) {
		if ((fd.filefd = dup(STDIN_FILENO)) == -1)
			err(1, "dup");
		if (lws_adopt_descriptor_vhost(lws_get_vhost_by_name(lctx,
		    "default"), LWS_ADOPT_RAW_FILE_DESC, fd, "leash", NULL) ==
		    NULL)
			errx(1, "cannot adopt the standard input");
	}
	if (away != NULL) {
		while (running && next_verb == NULL)
			lws_service(lctx, 0);
		if (next_verb != NULL && running)
			go_on();
		lws_context_destroy(lctx);
		return (0);
	}

	/* The port is there: now the desktop may leave its monitor. */
	if (argc > 0) {
		if (strcmp(argv[0], "new") != 0 && argc > 1)
			desk = argv[1];		/* start_failed names it */
		desk = strcmp(argv[0], "new") == 0 ? desk_new(argv) :
		    desk_pick(argv[1]);
	}
	if (stopped)
		return (0);
	if ((dpy = wl_display_connect(desk)) == NULL)
		errx(1, "no Wayland display");
	/* First: the virtual output is there only then. */
	if (argc > 0) {
		desk_attach(dpy, desk);
		attached = true;
		remote_menu(menu_told);
		/* An old one cannot: attach_lock alone locks it. */
		if (begin_locked && remote.lock && !remote.old) {
			remote_lock();
			wl_display_roundtrip(dpy);
			if (!remote.locked)
				errx(1, "%s does not lock", desk);
		}
	}
	wl_registry_add_listener(wl_display_get_registry(dpy),
	    &registry_listener, NULL);
	wl_display_roundtrip(dpy);
	wl_display_roundtrip(dpy);	/* the names of the outputs */
	if (shm == NULL || seat == NULL || output == NULL ||
	    copy_mgr == NULL || kbd_mgr == NULL || ptr_mgr == NULL)
		errx(1, "the compositor lacks screencopy or virtual input");
	make_input();
	if (clip_mgr != NULL) {
		clip_dev = zwlr_data_control_manager_v1_get_data_device(
		    clip_mgr, seat);
		zwlr_data_control_device_v1_add_listener(clip_dev,
		    &clip_dev_listener, NULL);
	} else
		warnx("no data control: the page's text does not paste");
	wl_display_roundtrip(dpy);
	if (attached && !remote.lock)
		warnx("no lock program: the desktop stays open when the "
		    "browser goes");
	if (strncmp(out_name, "HEADLESS-", 9) != 0)
		printf("output %s is a monitor: it keeps its mode\n", out_name);

	if ((fd.filefd = dup(wl_display_get_fd(dpy))) == -1)
		err(1, "dup");
	if (lws_adopt_descriptor_vhost(lws_get_vhost_by_name(lctx, "default"),
	    LWS_ADOPT_RAW_FILE_DESC, fd, "wl", NULL) == NULL)
		errx(1, "cannot adopt the Wayland socket");
	if (token_fd != -1)
		;		/* the page is there, and waits */
	else if (private)
		printf(CONNECT_MARK "%s %s\n", sock_path, token);
	else
		printf("http://127.0.0.1:%d/#%s\n", port, token);

	started = true;

	while (running && next_verb == NULL) {
		pump();
		if (wl_display_dispatch_pending(dpy) == -1)
			break;
		if (wl_display_flush(dpy) == -1 && errno != EAGAIN)
			break;
		lws_service(lctx, 0);
	}
	/* A write can find the end first: EPIPE is no display error. */
	if (running && next_verb == NULL)
		desk_gone();
	if (next_verb != NULL && !stopped)
		go_on();
	lws_context_destroy(lctx);
	wl_display_disconnect(dpy);
	return (broken);
}
