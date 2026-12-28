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
 * test_console -- the remote console end to end: a headless swm-wl, its
 * swm-console, and this program as the browser.  It paints what it is
 * sent, as the page does, and compares its picture with grim's copy of
 * the output.
 *
 * usage: test_console swm-wl swm-console wl_testapp wl_test_client testkeys
 *     stream|gpu|lock|both|programs|connect|menu
 *
 * gpu is the picture again with the GPU's renderer, whose pixels may have
 * red and blue the other way round.
 *
 * connect goes through a real sshd of its own, on the loopback interface.
 *
 * testkeys is swm-wl's test build: a keyboard there before the desktop
 * goes remote is the desk's.  wl_lock_client and wl_vkbd are beside the
 * test app.
 */

#define _GNU_SOURCE	/* pipe2 */

#include "tally.h"

#include <sys/param.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>

#include <netinet/in.h>
#include <netinet/tcp.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <turbojpeg.h>
#include <wels/codec_api.h>
#include <zlib.h>

#define WAIT		15000		/* ms: a loaded box is no failure */
#define LIMIT		240		/* s: a part that hangs ends */
#define OUT_W		1280		/* the output, before a browser asks */
#define OUT_H		720
#define PART		(1 << 18)	/* a refresh's most pixels */
#define TEXT_MAX	(1 << 20)
#define MSG_MAX		(64 << 20)

enum { ZLIB, JPEG, H264, TEXT, MENU, KINDS };

static const char	*wl_bin, *console_bin, *app_bin, *client_bin,
			*keys_bin;
static char		 dir[] = "/tmp/test_console.XXXXXX";
static char		 token[33];
static int		 port;
static bool		 patient;	/* no server is no error */
static const char	*renderer = "pixman";
static pid_t		 pids[16];
static size_t		 npids;
static pid_t		 self;
static int		 app2_in;	/* wayland-1's program */

/* --- The programs --------------------------------------------------------- */

static void
stop(pid_t pid, int *status)
{
	int64_t	end = now_ms() + 15000;	/* a lock takes 4 s of it */
	size_t	i;
	int	st = -1;

	kill(pid, SIGTERM);
	while (waitpid(pid, &st, WNOHANG) == 0) {
		if (now_ms() > end) {
			kill(pid, SIGKILL);
			waitpid(pid, &st, 0);
			break;
		}
		usleep(10000);
	}
	for (i = 0; i < npids; i++)
		if (pids[i] == pid)
			pids[i] = pids[--npids];
	if (status != NULL)
		*status = st;
}

/* The process that listens on a Wayland socket. */
static pid_t
listener(const char *name)
{
	struct sockaddr_un	 sa;
	struct ucred		 uc = { .pid = -1 };
	socklen_t		 len = sizeof(uc);
	int			 s;

	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s/%s", dir, name);
	if ((s = socket(AF_UNIX, SOCK_STREAM, 0)) == -1)
		err(1, "socket");
	if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) == 0)
		(void)getsockopt(s, SOL_SOCKET, SO_PEERCRED, &uc, &len);
	close(s);
	return (uc.pid);
}

/* Nobody does any more. */
static bool
no_listener(const char *name)
{
	int64_t	end = now_ms() + WAIT;

	while (listener(name) > 0) {
		if (now_ms() > end)
			return (false);
		usleep(20000);
	}
	return (true);
}

static void
clean(void)
{
	char	cmd[64], name[16];
	pid_t	pid;
	int	i;

	/* Not of a child that a signal ends before its exec. */
	if (getpid() != self)
		return;
	while (npids > 0)
		stop(pids[npids - 1], NULL);
	/* A desktop of new is no child, and outlives this. */
	for (i = 0; i < 10; i++) {
		snprintf(name, sizeof(name), "wayland-%d", i);
		if ((pid = listener(name)) > 1)
			kill(pid, SIGTERM);
	}
	snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
	if (system(cmd) != 0)
		warnx("%s stays", dir);
}

static void
on_signal(int sig)
{
	exit(128 + sig);
}

/* A child, its stdout and stderr in dir/name, its stdin from *in. */
static pid_t
start(const char *name, int *in, const char *const *argv)
{
	char	path[128];
	pid_t	pid;
	int	p[2] = { -1, -1 }, fd;

	if (in != NULL && pipe2(p, O_CLOEXEC) == -1)
		err(1, "pipe2");
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if ((fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
	    0600)) == -1)
		err(1, "%s", path);
	if ((pid = fork()) == -1)
		err(1, "fork");
	if (pid == 0) {
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		signal(SIGINT, SIG_DFL);
		signal(SIGTERM, SIG_DFL);
		dup2(in != NULL ? p[0] : open("/dev/null", O_RDONLY), 0);
		dup2(fd, 1);
		dup2(fd, 2);
		execv(argv[0], (char *const *)(uintptr_t)argv);
		_exit(127);
	}
	close(fd);
	if (in != NULL) {
		close(p[0]);
		*in = p[1];
	}
	pids[npids++] = pid;
	return (pid);
}

/* What the child wrote so far. */
static const char *
said(const char *name)
{
	static char	 buf[1 << 18];
	char		 path[128];
	size_t		 n;
	FILE		*fp;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if ((fp = fopen(path, "r")) == NULL)
		err(1, "%s", path);
	n = fread(buf, 1, sizeof(buf) - 1, fp);
	buf[n] = '\0';
	fclose(fp);
	return (buf);
}

/* Give the test app a command. */
static void
tell(int fd, const char *cmd)
{
	if (dprintf(fd, "%s\n", cmd) < 0)
		err(1, "wl_testapp");
}

/* --- The browser ---------------------------------------------------------- */

struct page {
	int		 fd;
	bool		 closed;
	bool		 mute;		/* it answers no frame */
	char		*menu;		/* the last */
	uint8_t		*in;		/* bytes of the socket, not used yet */
	size_t		 len, cap;
	uint32_t	 w, h;
	uint32_t	*px;		/* the picture: 0xffRRGGBB */
	uint32_t	 seq;		/* the last frame */
	unsigned int	 n[KINDS];	/* messages of each kind */
	unsigned int	 keys;		/* H.264 key frames */
	unsigned int	 bad;		/* what no page could paint */
	uint32_t	 most;		/* the most pixels in a zlib message */
	char		*text;
	ISVCDecoder	*dec;
};

static int
dial(void)
{
	struct sockaddr_in	sa;
	int			s, one = 1;

	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)port);
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if ((s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)) == -1)
		err(1, "socket");
	if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) == -1) {
		close(s);
		return (-1);
	}
	(void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	return (s);
}

/* An upgrade: its status, 0 when hung up; the socket in *fd when open. */
static int
upgrade(const char *host, const char *origin, const char *tok, int *fd)
{
	char	req[768], rsp[1024];
	size_t	n = 0;
	int	s, code = 0;

	if ((s = dial()) == -1) {
		if (patient)
			return (0);
		err(1, "connect");
	}
	snprintf(req, sizeof(req),
	    "GET /?t=%s HTTP/1.1\r\n"
	    "Host: %s:%d\r\n"
	    "%s%s%s"
	    "Connection: Upgrade\r\n"
	    "Upgrade: websocket\r\n"
	    "Sec-WebSocket-Version: 13\r\n"
	    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
	    "Sec-WebSocket-Protocol: screen\r\n"
	    "\r\n", tok, host, port, origin ? "Origin: " : "",
	    origin ? origin : "", origin ? "\r\n" : "");
	if (write(s, req, strlen(req)) != (ssize_t)strlen(req))
		err(1, "write");
	/* A byte at a time: what follows the header is the socket's. */
	while (n < sizeof(rsp) - 1 && read(s, rsp + n, 1) == 1) {
		rsp[++n] = '\0';
		if (n >= 4 && strcmp(rsp + n - 4, "\r\n\r\n") == 0)
			break;
	}
	if (n > 0 && sscanf(rsp, "HTTP/1.1 %d", &code) != 1)
		code = -1;
	if (fd != NULL && code == 101)
		*fd = s;
	else
		close(s);
	return (code);
}

static void
page_open(struct page *p)
{
	char	origin[64];
	int64_t	end = now_ms() + WAIT;

	memset(p, 0, sizeof(*p));
	p->fd = -1;
	snprintf(origin, sizeof(origin), "http://127.0.0.1:%d", port);
	while (upgrade("127.0.0.1", origin, token, &p->fd) != 101)
		if (now_ms() > end)
			errx(1, "swm-console takes no browser");
}

static void
page_close(struct page *p)
{
	close(p->fd);
	free(p->in);
	free(p->px);
	free(p->text);
	free(p->menu);
	if (p->dec != NULL) {
		(*p->dec)->Uninitialize(p->dec);
		WelsDestroyDecoder(p->dec);
	}
}

/* A binary message; the mask is there, as it must be, and is zero. */
static void
say(struct page *p, const void *msg, size_t len)
{
	uint8_t	h[14] = { 0x82 };
	size_t	n = 2, i, off;
	ssize_t	k;

	if (len < 126)
		h[1] = (uint8_t)(0x80 | len);
	else if (len < 65536) {
		h[1] = 0x80 | 126;
		h[n++] = (uint8_t)(len >> 8);
		h[n++] = (uint8_t)len;
	} else {
		h[1] = 0x80 | 127;
		for (i = 0; i < 8; i++)
			h[n++] = (uint8_t)((uint64_t)len >> (56 - 8 * i));
	}
	n += 4;
	if (write(p->fd, h, n) != (ssize_t)n)
		p->closed = true;
	for (off = 0; off < len && !p->closed; off += (size_t)k)
		if ((k = write(p->fd, (const uint8_t *)msg + off,
		    len - off)) <= 0) {
			p->closed = true;
			break;
		}
}

static void
say2(struct page *p, char t, uint32_t a, uint32_t b)
{
	uint8_t	m[5] = { (uint8_t)t, (uint8_t)a, (uint8_t)(a >> 8),
	    (uint8_t)b, (uint8_t)(b >> 8) };

	say(p, m, sizeof(m));
}

static void
answer(struct page *p)
{
	say2(p, 'a', p->seq & 0xffff, p->seq >> 16);
}

static uint32_t
get16(const uint8_t *p)
{
	return ((uint32_t)p[0] | (uint32_t)p[1] << 8);
}

/* An H.264 frame as BGRX at px; false when it gives no picture. */
static bool
video(struct page *p, const uint8_t *d, size_t len, uint32_t *px)
{
	const unsigned char	*plane[3];
	unsigned char		*yuv[3] = { NULL, NULL, NULL };
	SDecodingParam		 dp;
	SBufferInfo		 bi;
	tjhandle		 tj;
	int			 stride[3], w, h, rv;

	if (p->dec == NULL) {
		memset(&dp, 0, sizeof(dp));
		dp.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
		if (WelsCreateDecoder(&p->dec) != 0 ||
		    (*p->dec)->Initialize(p->dec, &dp) != 0)
			errx(1, "no H.264 decoder");
	}
	memset(&bi, 0, sizeof(bi));
	if ((*p->dec)->DecodeFrameNoDelay(p->dec, d, (int)len, yuv, &bi) != 0 ||
	    bi.iBufferStatus != 1)
		return (false);
	w = bi.UsrData.sSystemBuffer.iWidth;
	h = bi.UsrData.sSystemBuffer.iHeight;
	if (w < (int)p->w || h < (int)p->h || w > (int)p->w + 1 ||
	    h > (int)p->h + 1)
		return (false);
	stride[0] = bi.UsrData.sSystemBuffer.iStride[0];
	stride[1] = stride[2] = bi.UsrData.sSystemBuffer.iStride[1];
	plane[0] = yuv[0];
	plane[1] = yuv[1];
	plane[2] = yuv[2];
	if ((tj = tjInitDecompress()) == NULL)
		errx(1, "tjInitDecompress");
	rv = tjDecodeYUVPlanes(tj, plane, stride, TJSAMP_420,
	    (unsigned char *)px, (int)p->w, (int)p->w * 4, (int)p->h,
	    TJPF_BGRX, 0);
	tjDestroy(tj);
	return (rv == 0);
}

/* A frame, painted as the page does; false when a page could not. */
static bool
paint(struct page *p, const uint8_t *m, size_t len)
{
	const uint8_t	*r, *body;
	uint8_t		*raw = NULL;
	uint32_t	*px, w, h, n, i, x, y, rw, rh, j, k, area = 0;
	uLongf		 zlen;
	size_t		 off = 0;
	tjhandle	 tj;
	int		 jw, jh, sub, cs;
	bool		 ok = false;

	if (len < 12 || m[0] > H264)
		return (false);
	n = get16(m + 2);
	w = get16(m + 8);
	h = get16(m + 10);
	p->seq = get16(m + 4) | get16(m + 6) << 16;
	if (w == 0 || h == 0 || n == 0 || len < 12 + (size_t)n * 8)
		return (false);
	if (w != p->w || h != p->h) {
		free(p->px);
		if ((p->px = calloc((size_t)w * h, 4)) == NULL)
			err(1, "calloc");
		p->w = w;
		p->h = h;
	}
	body = m + 12 + n * 8;
	len -= 12 + (size_t)n * 8;
	for (i = 0, r = m + 12; i < n; i++, r += 8) {
		if (get16(r) + get16(r + 4) > w ||
		    get16(r + 2) + get16(r + 6) > h)
			return (false);
		area += get16(r + 4) * get16(r + 6);
	}
	if ((px = malloc(MAX((size_t)w * h, area) * 4)) == NULL)
		err(1, "malloc");
	if (m[0] == ZLIB) {
		zlen = (uLongf)area * 4;
		if ((raw = malloc(zlen)) == NULL)
			err(1, "malloc");
		ok = uncompress(raw, &zlen, body, (uLong)len) == Z_OK &&
		    zlen == (uLongf)area * 4;
		p->most = MAX(p->most, area);
	} else if (m[0] == JPEG) {
		if ((tj = tjInitDecompress()) == NULL)
			errx(1, "tjInitDecompress");
		ok = n == 1 && tjDecompressHeader3(tj, body,
		    (unsigned long)len, &jw, &jh, &sub, &cs) == 0 &&
		    (uint32_t)jw == get16(m + 16) &&
		    (uint32_t)jh == get16(m + 18) &&
		    tjDecompress2(tj, body, (unsigned long)len,
		    (unsigned char *)px, jw, 0, jh, TJPF_BGRX, 0) == 0;
		tjDestroy(tj);
	} else {
		p->keys += m[1] == 1;
		/* The first is a key frame, or no page could decode it. */
		ok = (p->dec != NULL || m[1] == 1) && video(p, body, len, px);
	}
	for (i = 0, r = m + 12; ok && i < n; i++, r += 8) {
		x = get16(r);
		y = get16(r + 2);
		rw = get16(r + 4);
		rh = get16(r + 6);
		for (j = 0; j < rh; j++)
			for (k = 0; k < rw; k++, off++)
				p->px[(y + j) * w + x + k] = 0xff000000 |
				    (m[0] == ZLIB ? (uint32_t)raw[off * 4] << 16 |
				    (uint32_t)raw[off * 4 + 1] << 8 |
				    raw[off * 4 + 2] : m[0] == JPEG ? px[off] :
				    px[(y + j) * w + x + k]);
	}
	free(raw);
	free(px);
	return (ok);
}

/* One message of the socket, if one comes in ms: painted and answered. */
static bool
hear(struct page *p, int ms)
{
	struct pollfd	pf = { .fd = p->fd, .events = POLLIN };
	int64_t		end = now_ms() + ms;
	uint64_t	len;
	size_t		h, i;
	ssize_t		n;
	bool		menu;

again:
	for (;;) {
		h = 2;
		len = p->len < 2 ? 0 : p->in[1] & 127;
		if (len == 126)
			h = 4;
		else if (len == 127)
			h = 10;
		if (p->len >= h) {
			if (h > 2)
				for (i = 2, len = 0; i < h; i++)
					len = len << 8 | p->in[i];
			if (len > MSG_MAX)
				errx(1, "a message of %llu bytes",
				    (unsigned long long)len);
			if (p->len >= h + len)
				break;
		}
		if (p->cap - p->len < 65536) {
			p->cap = p->cap * 2 + 65536;
			if ((p->in = realloc(p->in, p->cap)) == NULL)
				err(1, "realloc");
		}
		if (p->closed || poll(&pf, 1, MAX((int)(end - now_ms()),
		    0)) <= 0)
			return (false);
		if ((n = read(p->fd, p->in + p->len, p->cap - p->len)) <= 0) {
			p->closed = true;
			return (false);
		}
		p->len += (size_t)n;
	}
	/* A close, or a message of more parts: swm-console sends none. */
	if (p->in[0] != 0x82) {
		p->closed = true;
		return (false);
	}
	if (len > 0 && p->in[h] == TEXT) {
		free(p->text);
		if ((p->text = strndup((char *)p->in + h + 1,
		    (size_t)len - 1)) == NULL)
			err(1, "strndup");
		p->n[TEXT]++;
	} else if (len > 0 && p->in[h] == MENU) {
		free(p->menu);
		if ((p->menu = strndup((char *)p->in + h + 1,
		    (size_t)len - 1)) == NULL)
			err(1, "strndup");
		p->n[MENU]++;
	} else {
		if (paint(p, p->in + h, (size_t)len))
			p->n[p->in[h]]++;
		else
			p->bad++;
		if (!p->mute)
			answer(p);
	}
	menu = len > 0 && p->in[h] == MENU;
	p->len -= h + (size_t)len;
	memmove(p->in, p->in + h + len, p->len);
	if (menu)		/* no frame, and no text: the next */
		goto again;
	return (true);
}

/* Paint for ms. */
static void
paint_for(struct page *p, int ms)
{
	int64_t	end = now_ms() + ms;

	while (now_ms() < end && !p->closed)
		(void)hear(p, (int)MAX(end - now_ms(), 0));
}

/* Paint until name has said what; false when it does not. */
static bool
paint_until(struct page *p, const char *name, const char *what)
{
	int64_t	end = now_ms() + WAIT;

	while (strstr(said(name), what) == NULL) {
		if (now_ms() > end)
			return (false);
		paint_for(p, 20);
	}
	return (true);
}

/*
 * Whether the picture is the output's, to the pixel, once it is still:
 * the bar's clock may change it between the two, so it tries again.
 */
static bool
exact(struct page *p)
{
	static const char	*argv[] = { "/bin/sh", "-c", "exec grim -t ppm "
	    "\"$XDG_RUNTIME_DIR/shot.ppm\"", NULL };
	char			 path[128];
	uint8_t			*rgb;
	unsigned int		 w, h;
	uint32_t		 i;
	int64_t			 end = now_ms() + WAIT;
	FILE			*fp;
	pid_t			 pid;
	int			 st;
	bool			 same = false;

	snprintf(path, sizeof(path), "%s/shot.ppm", dir);
	while (!same && now_ms() < end && !p->closed) {
		/* 200 ms with no change, then the refresh in its parts. */
		while (hear(p, 400))
			;
		pid = start("grim.log", NULL, argv);
		while (waitpid(pid, &st, WNOHANG) == 0)
			paint_for(p, 10);
		npids--;
		if (st != 0 || (fp = fopen(path, "r")) == NULL)
			errx(1, "grim: %s", said("grim.log"));
		if (fscanf(fp, "P6 %u %u 255", &w, &h) != 2 ||
		    fgetc(fp) == EOF)
			errx(1, "%s: no picture", path);
		if (w == p->w && h == p->h) {
			if ((rgb = malloc((size_t)w * h * 3)) == NULL)
				err(1, "malloc");
			same = fread(rgb, 3, (size_t)w * h, fp) ==
			    (size_t)w * h;
			for (i = 0; same && i < w * h; i++)
				same = p->px[i] == (0xff000000 |
				    (uint32_t)rgb[i * 3] << 16 |
				    (uint32_t)rgb[i * 3 + 1] << 8 |
				    rgb[i * 3 + 2]);
			free(rgb);
		}
		fclose(fp);
	}
	return (same);
}

static void
none(struct page *p)
{
	memset(p->n, 0, sizeof(p->n));
	p->keys = p->most = 0;
}

/* --- The tests ------------------------------------------------------------ */

/* Every pixel changes at each frame, until the client is stopped. */
static pid_t
motion(void)
{
	const char	*argv[] = { client_bin, "-A", "-d", "0", NULL };

	return (start("motion.log", NULL, argv));
}

/* The program gives the page itself, menu and all, and no other file. */
static bool
gives(const char *path, const char *what)
{
	static char	rsp[1 << 16];
	char		req[128];
	size_t		n = 0;
	ssize_t		k;
	int		s;

	if ((s = dial()) == -1)
		err(1, "connect");
	(void)snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\n"
	    "Host: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", path, port);
	if (write(s, req, strlen(req)) != (ssize_t)strlen(req))
		err(1, "write");
	while (n < sizeof(rsp) - 1 &&
	    (k = read(s, rsp + n, sizeof(rsp) - 1 - n)) > 0)
		n += (size_t)k;
	rsp[n] = '\0';
	close(s);
	return (strstr(rsp, what) != NULL);
}

static void
test_access(void)
{
	char		own[64], other[33];
	struct page	p, q;

	tally_check(gives("/", "<nav id=\"menu\"") &&
	    !gives("/../main.c", " 200 ") && !gives("/none", " 200 "),
	    "the page is there, and no other file");

	snprintf(own, sizeof(own), "http://127.0.0.1:%d", port);
	memcpy(other, token, sizeof(other));
	other[31] = other[31] == '0' ? '1' : '0';
	tally_check(upgrade("127.0.0.1", own, other, NULL) != 101,
	    "a wrong token is refused");
	tally_check(upgrade("127.0.0.1", own, "", NULL) != 101,
	    "no token is refused");
	tally_check(upgrade("127.0.0.1", "http://evil.example", token,
	    NULL) != 101, "another site's page is refused");
	tally_check(upgrade("127.0.0.1", NULL, token, NULL) != 101,
	    "an upgrade that names no origin is refused");
	snprintf(own, sizeof(own), "http://evil.example:%d", port);
	tally_check(upgrade("evil.example", own, token, NULL) != 101,
	    "a name that is rebound to 127.0.0.1 is refused");

	page_open(&p);
	(void)hear(&p, WAIT);
	page_open(&q);
	paint_for(&q, 1000);
	tally_check(q.closed && q.n[ZLIB] + q.n[JPEG] == 0,
	    "a second browser gets no picture");
	paint_for(&p, 100);
	tally_check(!p.closed, "and the first keeps its own");
	page_close(&q);
	page_close(&p);
}

static void
test_picture(void)
{
	static const uint32_t	 size[][2] = { { 1001, 613 }, { 1280, 720 } };
	struct page		 p;
	uint32_t		*was;
	size_t			 i;

	page_open(&p);
	(void)hear(&p, WAIT);
	tally_check(p.w == OUT_W && p.h == OUT_H, "the first frame is the "
	    "whole output, %ux%u", p.w, p.h);
	tally_check(exact(&p), "the picture is exact");
	if ((was = malloc((size_t)p.w * p.h * 4)) == NULL)
		err(1, "malloc");
	memcpy(was, p.px, (size_t)p.w * p.h * 4);

	for (i = 0; i < 2; i++) {
		say2(&p, 's', size[i][0], size[i][1]);
		paint_for(&p, 300);
		tally_check(exact(&p) && p.w == size[i][0] &&
		    p.h == size[i][1], "the page's size, %ux%u, and exact",
		    p.w, p.h);
	}
	say2(&p, 's', 1, 1);
	paint_for(&p, 300);
	tally_check(exact(&p) && p.w == 320 && p.h == 200,
	    "a page of no size gets %ux%u", p.w, p.h);
	say2(&p, 's', OUT_W, OUT_H);
	paint_for(&p, 300);
	tally_check(exact(&p) && p.w == OUT_W, "and its size again");
	tally_check(p.bad == 0, "each frame could be painted");
	free(was);
	page_close(&p);
}

static void
test_motion(int in)
{
	struct page	p;
	pid_t		pid;
	unsigned int	n;

	page_open(&p);
	(void)exact(&p);
	none(&p);
	pid = motion();
	paint_for(&p, 1500);
	tally_check(p.n[JPEG] > 5 && p.n[H264] == 0,
	    "without a decoder, motion is JPEG: %u frames", p.n[JPEG]);
	/*
	 * A dialog in the other window, beside the motion: the JPEG's box
	 * holds both, and what is between them, which did not change.
	 */
	tell(in, "transient 64x64");
	(void)paint_until(&p, "app.log", "TRANSIENT_MAPPED");
	paint_for(&p, 300);
	tell(in, "close_transient");
	paint_for(&p, 300);
	stop(pid, NULL);
	tally_check(exact(&p), "after the JPEGs, the picture is exact");
	pid = motion();

	say2(&p, 'v', 1, 0);
	paint_for(&p, 200);
	none(&p);
	paint_for(&p, 1500);
	tally_check(p.n[H264] > 5 && p.n[JPEG] == 0,
	    "with one, it is H.264: %u frames", p.n[H264]);

	/* The decoder is lost: it starts anew, from a key frame. */
	none(&p);
	say2(&p, 'v', 1, 1);
	paint_for(&p, 1000);
	tally_check(p.keys == 1 && p.n[H264] > 1,
	    "a lost decoder gets one key frame");

	/* A page that does not paint: the frames wait in the compositor. */
	none(&p);
	p.mute = true;
	paint_for(&p, 2000);
	n = p.n[H264] + p.n[JPEG] + p.n[ZLIB];
	tally_check(n < 32, "a page that does not paint gets %u frames in "
	    "2 s", n);
	none(&p);
	p.mute = false;
	answer(&p);
	paint_for(&p, 1000);
	tally_check(p.n[H264] > 5, "and all again once it does");

	/* Still: exact again, in parts that hold up no new frame. */
	none(&p);
	stop(pid, NULL);
	tally_check(exact(&p), "after the motion, the picture is exact");
	tally_check(p.n[ZLIB] > 1 && p.most <= PART,
	    "it came in %u parts, of %u pixels at most", p.n[ZLIB], p.most);
	none(&p);
	paint_for(&p, 1500);
	tally_check(p.n[ZLIB] + p.n[JPEG] + p.n[H264] < 6,
	    "then all is still");
	tally_check(p.bad == 0, "each frame could be painted");
	page_close(&p);
}

/* A key down and up, as the test app sees it. */
static void
tap(struct page *p, uint32_t code, const char *name)
{
	char	what[32];

	say2(p, 'k', code, 1);
	say2(p, 'k', code, 0);
	snprintf(what, sizeof(what), "KEY release %s ", name);
	if (!paint_until(p, "app.log", what))
		tally_detail("no %s at the test app", name);
}

static void
test_input(int in)
{
	struct page	p;

	page_open(&p);
	(void)hear(&p, WAIT);
	tell(in, "focus");
	(void)paint_until(&p, "app.log", "FOCUS_IN");
	say2(&p, 'k', 30, 1);		/* KEY_A */
	tally_check(paint_until(&p, "app.log", "KEY press a "),
	    "a key goes down");
	say2(&p, 'k', 30, 0);
	tally_check(paint_until(&p, "app.log", "KEY release a "),
	    "and up");
	say2(&p, 'm', 32768, 32768);
	say2(&p, 'b', 0, 1);
	say2(&p, 'b', 0, 0);
	tally_check(paint_until(&p, "app.log", "BUTTON 272 release"),
	    "the pointer clicks");
	say2(&p, 'w', 0, 15);
	tally_check(paint_until(&p, "app.log", "AXIS"), "the wheel turns");

	/* What no page sends must not stop the console. */
	say2(&p, 'k', 65535, 1);
	say2(&p, 'b', 99, 1);
	say2(&p, 'a', 4711, 4711);
	say2(&p, 'Z', 1, 1);
	say(&p, "k", 1);
	say(&p, "", 0);
	say2(&p, 'k', 48, 1);		/* KEY_B, held as the page goes */
	tally_check(paint_until(&p, "app.log", "KEY press b "),
	    "wrong messages do no harm");
	page_close(&p);
	page_open(&p);
	tally_check(paint_until(&p, "app.log", "KEY release b "),
	    "a page that goes leaves no key down");
	page_close(&p);
}

static void
test_text(int in)
{
	struct page	 p;
	char		*big;
	unsigned int	 n;
	int64_t		 end;

	page_open(&p);
	(void)hear(&p, WAIT);
	say(&p, "coutside", 8);
	paint_for(&p, 300);
	tell(in, "paste");
	tally_check(paint_until(&p, "app.log", "\nPASTE outside\n"),
	    "the page's text is in the clipboard");
	tell(in, "ppaste");
	tally_check(paint_until(&p, "app.log", "\nPPASTE outside\n"),
	    "and in the selection");

	/* A copy needs an input newer than the text it replaces. */
	n = p.n[TEXT];
	tap(&p, 46, "c");		/* KEY_C */
	tell(in, "copy inside");
	for (end = now_ms() + WAIT; now_ms() < end && (p.text == NULL ||
	    strcmp(p.text, "inside") != 0);)
		paint_for(&p, 20);
	tally_check(p.n[TEXT] > n && p.text != NULL &&
	    strcmp(p.text, "inside") == 0,
	    "what is copied goes to the page");
	tap(&p, 47, "v");		/* KEY_V */
	tell(in, "pcopy picked");
	for (end = now_ms() + WAIT; now_ms() < end && (p.text == NULL ||
	    strcmp(p.text, "picked") != 0);)
		paint_for(&p, 20);
	tally_check(p.text != NULL && strcmp(p.text, "picked") == 0,
	    "and what is only selected");

	if ((big = malloc(TEXT_MAX + 2)) == NULL)
		err(1, "malloc");
	memset(big, 'x', TEXT_MAX + 2);
	big[0] = 'c';
	say(&p, big, TEXT_MAX + 2);
	paint_for(&p, 2000);
	tally_check(p.closed, "a text of more than 1 MiB ends the page");
	free(big);
	page_close(&p);
	page_open(&p);
	tally_check(hear(&p, WAIT) && p.bad == 0, "and the next one starts");
	page_close(&p);
}

/* A free port: the kernel's pick, given back for swm-console to take. */
static int
free_port(void)
{
	struct sockaddr_in	sa;
	socklen_t		len = sizeof(sa);
	int			s;

	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if ((s = socket(AF_INET, SOCK_STREAM, 0)) == -1 ||
	    bind(s, (struct sockaddr *)&sa, sizeof(sa)) == -1 ||
	    getsockname(s, (struct sockaddr *)&sa, &len) == -1)
		err(1, "a free port");
	close(s);
	return (ntohs(sa.sin_port));
}

/* A console on a free port, up: page_open finds it. */
static pid_t
console(const char *log, const char *cmd, const char *a, const char *b)
{
	char		 num[8];
	const char	*argv[] = { console_bin, "-p", num, cmd, a, b, NULL };
	const char	*url;
	int64_t		 end = now_ms() + WAIT;
	pid_t		 pid;

	port = free_port();
	snprintf(num, sizeof(num), "%d", port);
	pid = start(log, NULL, argv);
	while ((url = strstr(said(log), "/#")) == NULL ||
	    sscanf(url, "/#%32[0-9a-f]\n", token) != 1) {
		if (now_ms() > end)
			errx(1, "swm-console: %s", said(log));
		usleep(5000);
	}
	return (pid);
}

/* It ends by itself, with no signal. */
static bool
ended(pid_t pid, int *st)
{
	int64_t	end = now_ms() + WAIT;
	size_t	i;

	while (waitpid(pid, st, WNOHANG) != pid) {
		if (now_ms() > end)
			return (false);
		usleep(10000);
	}
	for (i = 0; i < npids; i++)
		if (pids[i] == pid)
			pids[i] = pids[--npids];
	return (true);
}

/* What a swm-console that ends by itself says; its status in *st. */
static const char *
command(const char *cmd, const char *a, int *st)
{
	const char	*argv[] = { console_bin, cmd, a, NULL };
	pid_t		 pid = start("command.log", NULL, argv);

	if (waitpid(pid, st, 0) != pid)
		err(1, "waitpid");
	npids--;
	return (said("command.log"));
}

/* A desktop leaves its monitor and comes back, and one has none. */
static void
test_desks(void)
{
	char		 conf[128];
	struct page	 p;
	const char	*s;
	int64_t		 end;
	pid_t		 pid, desk;
	int		 st;

	s = command("ls", NULL, &st);
	tally_check(st == 0 && strcmp(s, "wayland-0: HEADLESS-1 1280x720\n")
	    == 0, "ls: the desktop is on its monitor");
	pid = console("attach.log", "attach", NULL, NULL);
	s = command("ls", NULL, &st);
	tally_check(strcmp(s, "wayland-0: remote 1280x720\n") == 0,
	    "attach: it is remote, and the monitor is off");
	page_open(&p);
	(void)hear(&p, WAIT);
	say2(&p, 's', 1100, 700);
	paint_for(&p, 300);
	tally_check(exact(&p) && p.w == 1100 && p.h == 700,
	    "the page has it, in its size");
	tally_check(strstr(said("app.log"), "CONFIGURED 1098x") != NULL,
	    "the window went with it");
	kill(pid, SIGKILL);
	stop(pid, NULL);
	page_close(&p);
	s = command("ls", NULL, &st);
	tally_check(strcmp(s, "wayland-0: remote 1100x700\n") == 0,
	    "a console that dies leaves it remote");
	pid = console("attach.log", "attach", "wayland-0", NULL);
	page_open(&p);
	(void)hear(&p, WAIT);
	tally_check(exact(&p), "the next one has it as it was");
	(void)command("detach", NULL, &st);
	tally_check(st == 0, "detach");
	paint_for(&p, WAIT);
	page_close(&p);
	tally_check(ended(pid, &st) && p.closed && WIFEXITED(st) && WEXITSTATUS(st) == 0 &&
	    strstr(said("attach.log"), "detached") != NULL,
	    "its console ends");
	tally_check(strstr(said("attach.log"), "no lock program") != NULL,
	    "it said that this desktop has no lock program");
	s = command("ls", NULL, &st);
	tally_check(strcmp(s, "wayland-0: HEADLESS-1 1280x720\n") == 0,
	    "and it is on the monitor again, in the mode it had");

	snprintf(conf, sizeof(conf), "%s/wl.conf", dir);
	pid = console("new.log", "new", "-f", conf);
	desk = listener("wayland-1");
	page_open(&p);
	tally_check(hear(&p, WAIT) && p.w == OUT_W, "new: the page has a "
	    "desktop of its own");
	page_close(&p);
	stop(pid, NULL);
	s = command("ls", NULL, &st);
	tally_check(strstr(s, "wayland-0: HEADLESS-1") != NULL &&
	    strstr(s, "wayland-1: remote") != NULL,
	    "it runs on when its console ends");
	(void)command("detach", "wayland-1", &st);
	tally_check(WEXITSTATUS(st) == 1 && strstr(command("ls", NULL, &st),
	    "wayland-1: remote") != NULL,
	    "it has no monitor to go back to, and stays");
	snprintf(conf, sizeof(conf), "%s/swm-console.wayland-1.log", dir);
	tally_check(access(conf, F_OK) == 0, "its log has its name");
	(void)command("attach", "wayland-7", &st);
	tally_check(WEXITSTATUS(st) == 1, "a name of no desktop is refused");
	if (desk > 1)
		kill(desk, SIGTERM);
	for (end = now_ms() + WAIT; listener("wayland-1") > 0 &&
	    now_ms() < end;)
		usleep(20000);
}

/* How often name has said what. */
static unsigned int
times(const char *name, const char *what)
{
	const char	*s;
	unsigned int	 n = 0;

	for (s = said(name); (s = strstr(s, what)) != NULL; s++)
		n++;
	return (n);
}

static bool
wait_times(struct page *p, const char *name, const char *what, unsigned int n)
{
	int64_t	end = now_ms() + WAIT;

	while (times(name, what) < n) {
		if (now_ms() > end)
			return (false);
		if (p != NULL)
			paint_for(p, 20);
		else
			usleep(20000);
	}
	return (true);
}

/* Whether ls prints that line for the desktop, in the end. */
static bool
listed(struct page *p, const char *line)
{
	int64_t	end = now_ms() + WAIT;
	int	st;

	while (strstr(command("ls", NULL, &st), line) == NULL) {
		if (now_ms() > end)
			return (false);
		if (p != NULL)
			paint_for(p, 50);
	}
	return (true);
}

/* The lock program: one whose password is Enter, or one that only ends. */
static void
lock_program(bool good)
{
	const char	*slash = strrchr(app_bin, '/');
	char		 path[256], tmp[260];
	FILE		*fp;

	snprintf(path, sizeof(path), "%s/lock.sh", dir);
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	if ((fp = fopen(tmp, "w")) == NULL)
		err(1, "%s", tmp);
	/* swm-wl gives what it starts no stdout: this has a log. */
	fprintf(fp, "#!/bin/sh\nexec >> %s/lock.log\n", dir);
	if (good)
		fprintf(fp, "echo $$ > %s/lock.pid\n"
		    "exec %.*s/wl_lock_client -k 28 -d 600000\n", dir,
		    (int)(slash - app_bin), app_bin);
	else
		fprintf(fp, "echo BAD\n");
	if (fclose(fp) != 0 || chmod(tmp, 0700) == -1 ||
	    rename(tmp, path) == -1)
		err(1, "%s", path);
}

/*
 * wayland-1: a desktop whose keyboard is *in, with an application.  With
 * more NULL its attach locks, as it does by default.
 */
static pid_t
lock_desktop(const char *outputs, const char *more, int *in)
{
	char		 conf[128], vkbd[256];
	const char	*wl[] = { keys_bin, "-f", conf, NULL };
	const char	*app[] = { app_bin, "-m", "-c", "33cc33", NULL };
	const char	*desk[] = { vkbd, NULL };
	const char	*slash = strrchr(app_bin, '/');
	FILE		*fp;
	pid_t		 wm;

	snprintf(conf, sizeof(conf), "%s/lock.log", dir);
	if ((fp = fopen(conf, "w")) == NULL)
		err(1, "%s", conf);
	fprintf(fp, "START\n");	/* "\nLOCKED\n" counts each lock */
	fclose(fp);
	lock_program(true);
	snprintf(vkbd, sizeof(vkbd), "%.*s/wl_vkbd", (int)(slash - app_bin),
	    app_bin);
	snprintf(conf, sizeof(conf), "%s/lock.conf", dir);
	if ((fp = fopen(conf, "w")) == NULL)
		err(1, "%s", conf);
	fprintf(fp, "session_default = host\nprogram[lock] = %s/lock.sh\n%s%s",
	    dir, more != NULL ? "attach_lock = 0\n" : "",
	    more != NULL ? more : "");
	fclose(fp);
	setenv("WLR_HEADLESS_OUTPUTS", outputs, 1);
	wm = start("wl2.log", NULL, wl);
	setenv("WAYLAND_DISPLAY", "wayland-1", 1);
	if (!listed(NULL, "wayland-1: HEADLESS-1"))
		errx(1, "testkeys: %s", said("wl2.log"));
	(void)start("app2.log", &app2_in, app);
	(void)start("desk.log", in, desk);
	(void)wait_times(NULL, "app2.log", "FOCUS_IN", 1);
	(void)wait_times(NULL, "desk.log", "READY", 1);
	return (wm);
}

#define LOCK_PX	0xff202040	/* wl_lock_client's */

static uint32_t
middle(const struct page *p)
{
	return (p->px[p->w * (p->h / 2) + p->w / 2]);
}

static void
enter(struct page *p)
{
	say2(p, 'k', 28, 1);
	say2(p, 'k', 28, 0);
	paint_for(p, 50);
}

/*
 * The page's password, till the lock is gone.  Before the page shows the
 * lock, a key can be lost: see lock_alone.
 */
static void
unlock(struct page *p)
{
	unsigned int	n = times("lock.log", "UNLOCKED\n");

	enter(p);
	(void)wait_times(p, "lock.log", "UNLOCKED\n", n + 1);
	paint_for(p, 100);
}

/* An evdev key at the page, till the application has it n times. */
static bool
type(struct page *p, int code, const char *what, unsigned int n)
{
	say2(p, 'k', code, 1);
	say2(p, 'k', code, 0);
	return (wait_times(p, "app2.log", what, n));
}

/* The lock program holds its nth lock, with the keyboard. */
static bool
lock_ready(struct page *p, unsigned int n)
{
	const char	*s, *last;
	int64_t		 end = now_ms() + WAIT;

	(void)wait_times(p, "lock.log", "\nLOCKED\n", n);
	for (;;) {
		last = NULL;
		for (s = said("lock.log"); (s = strstr(s, "\nLOCKED\n")) !=
		    NULL; s++)
			last = s;
		if (last != NULL && strstr(last, "KBD_ENTER") != NULL)
			return (times("lock.log", "\nLOCKED\n") == n);
		if (now_ms() > end)
			return (false);
		if (p != NULL)
			paint_for(p, 20);
		else
			usleep(20000);
	}
}

/* A JPEG's colors are a little off. */
static bool
near(uint32_t a, uint32_t b)
{
	int	i;

	for (i = 0; i < 24; i += 8)
		if (abs((int)(a >> i & 255) - (int)(b >> i & 255)) > 8)
			return (false);
	return (true);
}

/* The page has this color in its middle, in a while. */
static bool
has_color(struct page *p, uint32_t px)
{
	int64_t	end = now_ms() + WAIT;

	while (p->w == 0 || !near(middle(p), px)) {
		if (now_ms() > end)
			return (false);
		(void)hear(p, 50);
	}
	return (true);
}

/* The page sees the lock, and nothing before it but black. */
static bool
lock_alone(struct page *p)
{
	int64_t		end = now_ms() + WAIT;
	uint32_t	px;

	for (;;) {
		px = p->w == 0 ? 0 : middle(p);
		if (px == LOCK_PX)
			return (true);
		if ((!near(px, 0) && !near(px, LOCK_PX)) || now_ms() > end) {
			printf("  the page has %08x\n", px);
			return (false);
		}
		(void)hear(p, 50);
	}
}

/* The lock when the browser goes, and the desk's keyboard. */
static void
test_lock(void)
{
	struct page	 p;
	pid_t		 pid, wm;
	unsigned int	 n;
	int		 in, st;

	wm = lock_desktop("1", "", &in);
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	(void)hear(&p, WAIT);
	tally_check(strstr(said("attach.log"), "no lock program") == NULL &&
	    strstr(said("lock.log"), "LOCKED") == NULL,
	    "with attach_lock 0, an attach does not lock");
	say2(&p, 'k', 30, 1);		/* KEY_A */
	say2(&p, 'k', 30, 0);
	tally_check(wait_times(&p, "app2.log", "KEY release a ", 1),
	    "the page types");
	tell(in, "key b");
	tally_check(wait_times(&p, "lock.log", "LOCKED", 1) &&
	    listed(&p, "wayland-1: remote 1280x720 HEADLESS-1"),
	    "a key at the desk locks, and lights the monitor");
	(void)wait_times(&p, "lock.log", "KBD_ENTER", 1);
	say2(&p, 'k', 28, 1);		/* KEY_ENTER */
	say2(&p, 'k', 28, 0);
	tally_check(listed(&p, "wayland-1: remote 1280x720\n"),
	    "the password from the page keeps the desktop there");

	page_close(&p);
	tally_check(wait_times(NULL, "lock.log", "\nLOCKED\n", 2),
	    "a browser that goes locks");
	page_open(&p);
	(void)hear(&p, WAIT);
	say2(&p, 'k', 28, 1);
	page_close(&p);
	tally_check(wait_times(NULL, "lock.log", "\nLOCKED\n", 3),
	    "so does one that goes as it unlocks");
	page_open(&p);
	(void)hear(&p, WAIT);
	tally_check(lock_alone(&p),
	    "the next one sees the lock alone");
	tell(in, "key b");		/* KEY_B is 48 */
	(void)listed(&p, "wayland-1: remote 1280x720 HEADLESS-1");
	tell(in, "key b");
	tell(in, "key Return");
	tally_check(listed(NULL, "wayland-1: HEADLESS-1 1280x720\n"),
	    "the password at the desk takes the desktop back");
	/* A press and a release. */
	tally_check(times("lock.log", "KEY 48\n") == 2,
	    "the lock had the desk's keys, but not the first");
	paint_for(&p, WAIT);
	page_close(&p);
	stop(pid, &st);
	tally_check(WIFEXITED(st) && WEXITSTATUS(st) == 0 &&
	    strstr(said("attach.log"), "detached") != NULL,
	    "and the console ends");
	tell(in, "key c");
	tally_check(wait_times(NULL, "app2.log", "KEY press c ", 1) &&
	    times("app2.log", "KEY press b ") == 0 &&
	    times("app2.log", "KEY press Return ") == 0,
	    "the desk types again, and what it typed before went nowhere");

	pid = console("attach.log", "attach", NULL, NULL);
	st = (int)times("lock.log", "\nLOCKED\n");
	kill(pid, SIGKILL);
	stop(pid, NULL);
	tally_check(wait_times(NULL, "lock.log", "\nLOCKED\n",
	    (unsigned int)st + 1),
	    "a console that dies before a browser comes locks");
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	(void)hear(&p, WAIT);
	(void)lock_alone(&p);
	unlock(&p);
	kill(pid, SIGKILL);
	stop(pid, NULL);
	tally_check(wait_times(NULL, "lock.log", "\nLOCKED\n",
	    (unsigned int)st + 2), "and one that dies with a browser");
	page_close(&p);

	/* Open again, and then detached. */
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	(void)hear(&p, WAIT);
	(void)lock_alone(&p);
	unlock(&p);
	n = times("lock.log", "\nLOCKED\n");
	(void)command("detach", NULL, &st);
	page_close(&p);
	stop(pid, NULL);
	st = st == 0 && listed(NULL, "wayland-1: HEADLESS-1");
	(void)lock_ready(NULL, n + 1);
	tell(in, "key d");
	n = times("lock.log", "UNLOCKED\n");
	tell(in, "key Return");
	(void)wait_times(NULL, "lock.log", "UNLOCKED\n", n + 1);
	tell(in, "key e");
	tally_check(st && wait_times(NULL, "app2.log", "KEY press e ", 1) &&
	    times("app2.log", "KEY press d ") == 0,
	    "detach gives the desk a locked desktop");
	close(in);
	stop(wm, &st);
	tally_check(WIFEXITED(st) && WEXITSTATUS(st) == 0,
	    "swm-wl ends in order");
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

/* By default the desktop locks before it leaves the desk. */
static void
test_attach_lock(void)
{
	struct page	 p;
	char		 conf[128];
	pid_t		 pid, two, wm, desk;
	unsigned int	 n;
	int64_t		 end;
	int		 in, st;

	wm = lock_desktop("1", NULL, &in);
	pid = console("attach.log", "attach", NULL, NULL);
	tally_check(lock_ready(NULL, 1), "an attach locks");
	page_open(&p);
	(void)hear(&p, WAIT);
	tally_check(lock_alone(&p), "the page sees the lock alone");
	unlock(&p);
	tally_check(type(&p, 30, "KEY release a ", 1) &&
	    times("app2.log", "KEY press") == 1,
	    "its password opens the desktop there");

	/* It goes with the open desktop's picture still lossy. */
	page_close(&p);
	(void)lock_ready(NULL, 2);
	page_open(&p);
	(void)hear(&p, WAIT);
	(void)lock_alone(&p);
	p.mute = true;
	enter(&p);
	while (near(middle(&p), LOCK_PX) || near(middle(&p), 0))
		if (!hear(&p, WAIT))
			break;
	page_close(&p);
	(void)lock_ready(NULL, 3);
	usleep(300000);
	page_open(&p);
	(void)hear(&p, WAIT);
	tally_check(lock_alone(&p),
	    "the next browser gets no picture of the last one");

	unlock(&p);
	two = console("attach2.log", "attach", NULL, NULL);
	tally_check(lock_ready(&p, 4),
	    "an attach by a second console locks it again");
	stop(two, NULL);
	page_close(&p);
	stop(pid, NULL);
	close(in);
	stop(wm, &st);

	/* The same configuration, and its lock program. */
	n = times("lock.log", "\nLOCKED\n");
	snprintf(conf, sizeof(conf), "%s/lock.conf", dir);
	pid = console("new.log", "new", "-f", conf);
	page_open(&p);
	(void)hear(&p, WAIT);
	paint_for(&p, 1000);
	tally_check(p.w == OUT_W &&
	    times("lock.log", "\nLOCKED\n") == n &&
	    strstr(said("swm-console.wayland-1.log"), "lock program") == NULL,
	    "a new desktop does not lock");
	page_close(&p);
	/* No keyboard is left there: only the lock. */
	tally_check(wait_times(NULL, "lock.log", "\nLOCKED\n", n + 1),
	    "till its browser goes");
	desk = listener("wayland-1");
	stop(pid, NULL);
	if (desk > 1)
		kill(desk, SIGTERM);
	for (end = now_ms() + WAIT; listener("wayland-1") > 0 &&
	    now_ms() < end;)
		usleep(20000);
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

#define BOTH	"wayland-1: remote 1280x720 HEADLESS-1 1280x720 " \
		"HEADLESS-2 1280x720\n"
#define DESK	"wayland-1: HEADLESS-1 1280x720 HEADLESS-2 1280x720\n"
#define AWAY	"wayland-1: remote 1280x720\n"

/* A key at the desk: the monitors show the nth lock. */
static bool
light(struct page *p, int in, unsigned int n)
{
	tell(in, "key x");
	return (listed(p, BOTH) && lock_ready(p, n));
}

static pid_t
lock_pid(void)
{
	pid_t	pid = (pid_t)atoi(said("lock.pid"));

	if (pid <= 1)
		errx(1, "no lock program");
	return (pid);
}

/* The lock program, stopped: its password's check takes a while. */
static pid_t
lock_stop(void)
{
	pid_t	pid = lock_pid();

	kill(pid, SIGSTOP);
	return (pid);
}

/* The lock program: its password's check will last until a SIGCONT. */
static pid_t
lock_slow(void)
{
	pid_t	pid = lock_pid();

	kill(pid, SIGUSR1);
	return (pid);
}

/* The nth such check has begun. */
static void
lock_held(struct page *p, unsigned int n)
{
	(void)wait_times(p, "lock.log", "HELD\n", n);
}

/* The desk and the browser at one lock. */
static void
test_both(void)
{
	struct page	 p;
	pid_t		 pid, wm, locker;
	unsigned int	 n, desk, more;
	int		 in;
	int64_t		 lit;

	wm = lock_desktop("2", "", &in);
	tally_check(system("wlr-randr | grep -q remote") != 0,
	    "no tool sees the virtual output");
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	(void)hear(&p, WAIT);
	tally_check(system("wlr-randr | grep -q remote") == 0 &&
	    system("wlr-randr --output HEADLESS-1 --on 2> /dev/null") != 0 &&
	    system("wlr-randr --output HEADLESS-remote --off "
	    "2> /dev/null") != 0 && listed(&p, AWAY),
	    "but when it is remote, and none turns an output on or off");

	/* The page's password is checked, and a key at the desk. */
	tally_check(light(&p, in, 1), "a key at the desk lights both monitors");
	locker = lock_slow();
	enter(&p);
	lock_held(&p, 1);
	tell(in, "key b");
	(void)wait_times(&p, "desk.log", "SENT b", 1);
	kill(locker, SIGCONT);
	tally_check(lock_ready(&p, 2) && listed(&p, BOTH),
	    "both typed: it locks again, for neither");
	lit = now_ms();
	enter(&p);
	tally_check(listed(&p, AWAY) && now_ms() - lit < 2500,
	    "the page's password turns the monitors off at once");
	tally_check(type(&p, 30, "KEY press a ", 1) &&
	    times("app2.log", "KEY press") == 1,
	    "and no key of the desk got through");

	/*
	 * A key at the desk as the unlock comes.  swm-wl reads both at once
	 * and drops the key, or reads it one step later: then it locks, as
	 * any key there does.
	 */
	(void)light(&p, in, 3);
	locker = lock_slow();
	enter(&p);
	lock_held(&p, 2);
	n = times("lock.log", "ASKED\n");
	desk = times("wl2.log", "a key at the desk");
	kill(wm, SIGSTOP);
	kill(locker, SIGCONT);
	(void)wait_times(NULL, "lock.log", "ASKED\n", n + 1);
	tell(in, "press z");
	(void)wait_times(NULL, "desk.log", "WROTE z", 1);
	kill(wm, SIGCONT);
	(void)wait_times(NULL, "desk.log", "SENT z", 1);
	tell(in, "release z");
	(void)wait_times(NULL, "desk.log", "SENT z", 2);
	more = times("wl2.log", "a key at the desk") - desk;
	if (more != 0) {
		(void)lock_ready(&p, 4);
		unlock(&p);
	}
	(void)listed(&p, AWAY);
	tally_check(type(&p, 30, "KEY press a ", 2) &&
	    times("app2.log", "KEY press") == 2,
	    "a key at the desk as it unlocks goes nowhere");

	/* A check that takes longer than the monitors are on. */
	(void)light(&p, in, 4 + more);
	locker = lock_slow();
	tell(in, "key Return");
	lock_held(&p, 3);
	(void)listed(&p, AWAY);
	kill(locker, SIGCONT);
	tally_check(lock_ready(&p, 5 + more),
	    "a slow check of the desk's password opens nothing for the page");
	unlock(&p);
	(void)type(&p, 30, "KEY press a ", 3);
	(void)light(&p, in, 6 + more);
	say2(&p, 's', 1000, 600);
	tally_check(listed(&p, "wayland-1: remote 1000x600 HEADLESS-1"),
	    "the page resizes it with the monitors on");
	say2(&p, 's', 1280, 720);
	tally_check(listed(&p, AWAY), "the monitors go off with no key");
	unlock(&p);

	/* The lock is there first: its covers come and go with the monitors. */
	page_close(&p);
	(void)lock_ready(NULL, 7 + more);
	page_open(&p);
	(void)hear(&p, WAIT);
	n = times("lock.log", "KBD_ENTER");
	tell(in, "key x");
	(void)wait_times(&p, "lock.log", "KBD_ENTER", n + 1);
	(void)listed(&p, AWAY);
	paint_for(&p, 300);
	unlock(&p);
	tally_check(type(&p, 30, "KEY press a ", 4),
	    "the lock keeps the keyboard when they go");
	page_close(&p);
	stop(pid, NULL);
	close(in);
	stop(wm, NULL);
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

/* Who watches, and lock programs that are slow, end, or are not there. */
static void
test_programs(void)
{
	char		 vkbd[256], vptr[256];
	const char	*slash = strrchr(app_bin, '/');
	const char	*other[] = { vkbd, NULL };
	const char	*mouse[] = { vptr, NULL };
	struct page	 p;
	pid_t		 pid, wm, locker;
	unsigned int	 n;
	int		 in, in2, ptr, st;

	snprintf(vkbd, sizeof(vkbd), "%.*s/wl_vkbd", (int)(slash - app_bin),
	    app_bin);
	snprintf(vptr, sizeof(vptr), "%.*s/wl_vptr", (int)(slash - app_bin),
	    app_bin);
	wm = lock_desktop("2", "", &in);
	(void)start("ptr.log", &ptr, mouse);
	(void)wait_times(NULL, "ptr.log", "READY", 1);
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	(void)hear(&p, WAIT);

	/* Another program's keyboard is nobody who watches. */
	(void)start("other.log", &in2, other);
	(void)wait_times(&p, "other.log", "READY", 1);
	page_close(&p);
	tally_check(wait_times(NULL, "lock.log", "\nLOCKED\n", 1),
	    "another program's keyboard does not stop the lock");
	tell(in2, "quit");
	(void)lock_ready(NULL, 1);

	/* Too slow to cover the monitors as they light. */
	page_open(&p);
	(void)hear(&p, WAIT);
	locker = lock_stop();
	tell(in, "key x");
	(void)listed(&p, BOTH);
	(void)listed(&p, AWAY);
	paint_for(&p, 300);
	tally_check(p.w == 1280 && middle(&p) == LOCK_PX,
	    "their covers do not hide the lock from the page");
	kill(locker, SIGCONT);

	/*
	 * The browser's keyboard goes and the lock comes with no keyboard;
	 * the desk's first key is held.
	 */
	unlock(&p);
	(void)type(&p, 30, "KEY press a ", 1);
	page_close(&p);
	(void)wait_times(NULL, "lock.log", "\nLOCKED\n", 2);
	(void)wait_times(NULL, "lock.log", "DRAWN", 2);
	tell(in, "press a");
	(void)listed(NULL, BOTH);
	(void)lock_ready(NULL, 2);
	usleep(400000);
	tell(in, "release a");
	tell(in, "key Return");
	tally_check(listed(NULL, DESK),
	    "the password after a key held long takes it back");
	stop(pid, NULL);

	/* One that only ends, then a good one. */
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	(void)hear(&p, WAIT);
	lock_program(false);
	(void)command("detach", NULL, &st);
	tally_check(st == 0 && wait_times(NULL, "lock.log", "BAD", 1),
	    "a lock program that ends: detach works");
	page_close(&p);
	stop(pid, NULL);
	tell(in, "key d");
	(void)wait_times(NULL, "desk.log", "SENT d", 1);
	lock_program(true);
	usleep(2100000);	/* the least between two starts */
	tell(in, "key d");
	tally_check(lock_ready(NULL, 3),
	    "a key starts it again, once it is repaired");
	n = times("lock.log", "UNLOCKED\n");
	tell(in, "key Return");
	(void)wait_times(NULL, "lock.log", "UNLOCKED\n", n + 1);
	tell(in, "key e");
	tally_check(wait_times(NULL, "app2.log", "KEY press e ", 1) &&
	    times("app2.log", "KEY press") == 2,
	    "and the desk has its desktop, and no key got there before");

	/* None at all. */
	snprintf(vkbd, sizeof(vkbd), "%s/lock.sh", dir);
	if (unlink(vkbd) == -1)
		err(1, "%s", vkbd);
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	(void)hear(&p, WAIT);
	tell(in, "key g");
	tell(in, "mods 1");
	(void)wait_times(&p, "desk.log", "SENT mods", 1);
	tally_check(type(&p, 30, "KEY press a ", 2) && listed(&p, AWAY) &&
	    strstr(said("app2.log"), " g ") == NULL &&
	    strstr(said("app2.log"), "MODS 1\n") == NULL,
	    "no lock program: a key at the desk does nothing");
	say2(&p, 'm', 32768, 32768);
	(void)wait_times(&p, "app2.log", "MOTION", 1);
	paint_for(&p, 100);
	n = times("app2.log", "MOTION");
	tell(ptr, "move 40 40");
	tell(ptr, "press");
	tell(ptr, "release");
	(void)wait_times(&p, "ptr.log", "SENT release", 1);
	tally_check(type(&p, 30, "KEY press a ", 3) &&
	    times("app2.log", "MOTION") == n &&
	    times("app2.log", "BUTTON") == 0, "nor does its pointer");
	page_close(&p);
	stop(pid, NULL);
	close(in);
	stop(wm, &st);
	tally_check(WIFEXITED(st) && WEXITSTATUS(st) == 0,
	    "swm-wl ends in order, remote, with two monitors");
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

/* What a command prints. */
static const char *
output_of(const char *cmd, char *buf, size_t len)
{
	FILE	*fp = popen(cmd, "r");
	size_t	 n;

	if (fp == NULL)
		err(1, "%s", cmd);
	n = fread(buf, 1, len - 1, fp);
	buf[n] = '\0';
	pclose(fp);
	return (buf);
}

#define PLACES	"wlr-randr | grep -E '^HEADLESS|Enabled|Position'"

/* A monitor that is off before the desktop leaves. */
static void
test_off(void)
{
	struct page	 p;
	char		 path[256], was[512], is[512];
	const char	*away[] = { path, "HEADLESS-remote", NULL };
	const char	*other[] = { path, "HEADLESS-2", NULL };
	const char	*slash = strrchr(app_bin, '/');
	pid_t		 pid, wm;
	int		 in, st, on;

	snprintf(path, sizeof(path), "%.*s/wl_power", (int)(slash - app_bin),
	    app_bin);
	wm = lock_desktop("2", "", &in);
	(void)output_of(PLACES, was, sizeof(was));
	(void)start("power2.log", &on, other);
	(void)wait_times(NULL, "power2.log", "READY", 1);
	tell(on, "off");
	tally_check(wait_times(NULL, "power2.log", "MODE off", 1) &&
	    strcmp(output_of(PLACES, is, sizeof(is)), was) == 0,
	    "a power tool turns a monitor off, and no other tool hears it");
	/* Its output leaves the layout, and that ends the power tool. */
	close(on);
	pid = console("attach.log", "attach", NULL, NULL);
	(void)command("detach", NULL, &st);
	stop(pid, NULL);
	(void)lock_ready(NULL, 1);
	tell(in, "key Return");
	(void)wait_times(NULL, "lock.log", "UNLOCKED\n", 1);
	(void)start("power2.log", &on, other);
	(void)wait_times(NULL, "power2.log", "READY", 1);
	tally_check(strstr(said("power2.log"), "MODE off") != NULL &&
	    strcmp(output_of(PLACES, is, sizeof(is)), was) == 0,
	    "the same after the desktop left and came back");
	tell(on, "on");
	(void)wait_times(NULL, "power2.log", "MODE on", 1);
	close(on);

	tally_check(system("wlr-randr --output HEADLESS-2 --off") == 0 &&
	    listed(NULL, "wayland-1: HEADLESS-1 1280x720\n"),
	    "a monitor is off");
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	(void)hear(&p, WAIT);
	(void)start("power1.log", &on, away);
	(void)wait_times(&p, "power1.log", "READY", 1);
	tell(on, "off");
	tally_check(wait_times(&p, "power1.log", "SENT off", 1) &&
	    strstr(said("power1.log"), "MODE off") == NULL &&
	    listed(&p, AWAY) &&
	    strstr(said("wl2.log"), "no power change") != NULL,
	    "no power tool turns the virtual output off");
	close(on);
	tell(in, "key b");
	tally_check(listed(&p,
	    "wayland-1: remote 1280x720 HEADLESS-1 1280x720\n"),
	    "a key at the desk lights only the monitor that was on");
	(void)lock_ready(&p, 2);
	tell(in, "key Return");
	tally_check(listed(&p, "wayland-1: HEADLESS-1 1280x720\n"),
	    "and the other one stays off when the desktop is back");
	page_close(&p);
	stop(pid, NULL);
	tally_check(system("wlr-randr --output HEADLESS-2 --on") == 0 &&
	    listed(NULL, DESK) &&
	    strcmp(output_of(PLACES, is, sizeof(is)), was) == 0,
	    "till a tool turns it on, and each has the place it had");
	close(in);
	stop(wm, NULL);
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

/* The only monitor, off before the desktop leaves. */
static void
test_off_only(void)
{
	struct page	 p;
	pid_t		 pid, wm;
	int		 in;

	wm = lock_desktop("1", "", &in);
	(void)system("wlr-randr --output HEADLESS-1 --off");
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	(void)hear(&p, WAIT);
	tell(in, "key b");
	tally_check(listed(&p,
	    "wayland-1: remote 1280x720 HEADLESS-1 1280x720\n"),
	    "the only monitor, off before: a key at the desk lights it");
	(void)lock_ready(&p, 1);
	tell(in, "key Return");
	tally_check(listed(&p, "wayland-1: HEADLESS-1 1280x720\n"),
	    "and the desktop is back on it");
	page_close(&p);
	stop(pid, NULL);
	close(in);
	stop(wm, NULL);
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

/* A monitor that does not go off: grim's picture of it is black. */
static void
test_stuck(void)
{
	struct page	 p;
	char		 so[256], n[64];
	const char	*slash = strrchr(app_bin, '/');
	const char	*lit = "cd \"$XDG_RUNTIME_DIR\" && "
	    "grim -o HEADLESS-1 -t ppm stuck.ppm && "
	    "tail -c +17 stuck.ppm | tr -d '\\000' | wc -c";
	pid_t		 pid, wm;
	int		 in;

	snprintf(so, sizeof(so), "%.*s/stuck_output.so",
	    (int)(slash - app_bin), app_bin);
	setenv("LD_PRELOAD", so, 1);
	wm = lock_desktop("1", "", &in);
	unsetenv("LD_PRELOAD");
	(void)wait_times(NULL, "app2.log", "MAPPED", 1);
	tally_check(atoi(output_of(lit, n, sizeof(n))) > 100000,
	    "a monitor shows the desktop");
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	tally_check(has_color(&p, 0xff196619) &&
	    strstr(said("wl2.log"), "HEADLESS-1: does not go off") != NULL &&
	    strcmp(output_of(lit, n, sizeof(n)), "0\n") == 0,
	    "it does not go off for the browser: it is black");
	page_close(&p);
	stop(pid, NULL);
	close(in);
	stop(wm, NULL);
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

/* Windows of a desktop that has no monitor. */
static void
test_none(void)
{
	char		 conf[128];
	const char	*wl[] = { keys_bin, "-f", conf, NULL };
	const char	*app[] = { app_bin, "-m", "-c", "33cc33", NULL };
	struct page	 p;
	pid_t		 pid, wm;
	int		 in, st;

	snprintf(conf, sizeof(conf), "%s/lock.conf", dir);
	setenv("WLR_HEADLESS_OUTPUTS", "0", 1);
	wm = start("wl2.log", NULL, wl);
	setenv("WAYLAND_DISPLAY", "wayland-1", 1);
	(void)listed(NULL, "wayland-1:");
	pid = start("app3.log", &in, app);
	(void)wait_times(NULL, "app3.log", "MAPPED", 1);
	close(in);
	stop(pid, NULL);
	(void)start("app2.log", &app2_in, app);
	tally_check(wait_times(NULL, "app2.log", "MAPPED", 1) &&
	    kill(wm, 0) == 0 && waitpid(wm, &st, WNOHANG) == 0,
	    "no monitor: a window opens and closes, and another opens");
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	tally_check(has_color(&p, 0xff196619), "the browser shows it");
	tally_check(type(&p, 30, "KEY press a ", 1), "and types in it");
	page_close(&p);
	stop(pid, NULL);
	stop(wm, &st);
	tally_check(WIFEXITED(st) && WEXITSTATUS(st) == 0,
	    "and swm-wl ends in order");
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

/* Two regions on a monitor: the one with the focus goes, and comes back. */
static void
test_region(void)
{
	const char	*app[] = { app_bin, "-c", "cc3333", NULL };
	struct page	 p;
	pid_t		 pid, wm;
	int		 in, st;

	wm = lock_desktop("1", "region = screen[1]:640x720+0+0\n"
	    "region = screen[1]:640x720+640+0\nbind[rg_next] = F5\n", &in);
	tell(in, "key F5");
	(void)wait_times(NULL, "desk.log", "SENT F5", 1);
	(void)start("app3.log", NULL, app);
	(void)wait_times(NULL, "app3.log", "FOCUS_IN", 1);
	pid = console("attach.log", "attach", NULL, NULL);
	page_open(&p);
	tally_check(has_color(&p, 0xff661919) && p.w == 1280,
	    "the region with the focus is the one that is remote");
	(void)command("detach", NULL, &st);
	page_close(&p);
	stop(pid, NULL);
	(void)lock_ready(NULL, 1);
	tell(in, "key Return");
	(void)wait_times(NULL, "lock.log", "UNLOCKED", 1);
	tally_check(wait_times(NULL, "app3.log", "CONFIGURED 638x", 2),
	    "and it is back in its place");
	close(in);
	stop(wm, NULL);
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

/* A program or a file of the test, dir/name. */
static void
put(const char *name, mode_t mode, const char *fmt, ...)
{
	char	path[128];
	va_list	ap;
	FILE	*fp;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if ((fp = fopen(path, "w")) == NULL)
		err(1, "%s", path);
	va_start(ap, fmt);
	vfprintf(fp, fmt, ap);
	va_end(ap);
	if (fclose(fp) != 0 || chmod(path, mode) == -1)
		err(1, "%s", path);
}

/*
 * An sshd for this user alone, and before the PATH an ssh that knows it as
 * "there" and an xdg-open that keeps the page.
 */
static void
ssh_start(const char *path)
{
	const char	*argv[] = { "/bin/sh", "-c", "exec \"$(command -v "
	    "sshd)\" -D -e -f \"$XDG_RUNTIME_DIR/sshd_config\"", NULL };
	char		 cmd[256], where[PATH_MAX], bin[PATH_MAX];
	int		 p = free_port();

	snprintf(cmd, sizeof(cmd), "cd %s && mkdir -p bin && for k in host user; "
	    "do ssh-keygen -q -t ed25519 -N '' -f $k; done", dir);
	if (system(cmd) != 0)
		errx(1, "ssh-keygen");
	if (realpath(console_bin, bin) == NULL)
		err(1, "%s", console_bin);
	*strrchr(bin, '/') = '\0';
	/* $SHELL there: a profile that writes, and sets the PATH. */
	put("shell", 0755, "#!/bin/sh\n[ \"$1\" = -l ] || exit 1\nshift\n"
	    "printf noise\nPATH=%s:$PATH\nexport PATH\nexec /bin/sh \"$@\"\n",
	    bin);
	put("sshd_config", 0600, "Port %d\nListenAddress 127.0.0.1\n"
	    "HostKey %s/host\nAuthorizedKeysFile %s/user.pub\n"
	    "StrictModes no\nPasswordAuthentication no\nPidFile none\n"
	    "SetEnv SHELL=%s/shell XDG_RUNTIME_DIR=%s\n", p, dir, dir, dir,
	    dir);
	put("ssh_config", 0600, "Host there gone\n\tHostName 127.0.0.1\n"
	    "\tPort %d\n\tIdentitiesOnly yes\n"
	    "\tBatchMode yes\n\tStrictHostKeyChecking no\n"
	    "\tUserKnownHostsFile /dev/null\n\tLogLevel ERROR\n"
	    "Host there\n\tIdentityFile %s/user\n"
	    "Host gone\n\tIdentityFile %s/none\n", p, dir, dir);
	put("bin/ssh", 0755, "#!/bin/sh\necho \"$@\" >> %s/ssh.args\n"
	    "PATH='%s'\nexec ssh -F %s/ssh_config \"$@\"\n", dir, path, dir);
	put("bin/xdg-open", 0755, "#!/bin/sh\necho \"$@\" >> %s/ssh.args\n"
	    "cp \"$1\" %s/open.new && mv %s/open.new %s/open.html\n", dir, dir,
	    dir, dir);
	snprintf(where, sizeof(where), "%s/bin:%s", dir, path);
	setenv("PATH", where, 1);
	(void)start("sshd.log", NULL, argv);
	(void)wait_times(NULL, "sshd.log", "listening", 1);
}

/* connect HOST [a [b]], till the browser has its page; 0: it ended. */
static pid_t
connect_page(const char *host, const char *a, const char *b, int *st)
{
	const char	*argv[] = { console_bin, "connect", host, a, b, NULL };
	const char	*url;
	int64_t		 end = now_ms() + WAIT;
	pid_t		 pid;

	put("open.html", 0600, "%s", "");
	put("ssh.args", 0600, "%s", "");
	pid = start("connect.log", NULL, argv);
	while ((url = strstr(said("open.html"), "http://127.0.0.1:")) ==
	    NULL || sscanf(url, "http://127.0.0.1:%d/#%32[0-9a-f]\"", &port,
	    token) != 2) {
		if (waitpid(pid, st, WNOHANG) == pid) {
			npids--;
			return (0);
		}
		if (now_ms() > end)
			errx(1, "connect: %s", said("connect.log"));
		usleep(10000);
	}
	return (pid);
}

/* The files that match, below the test's directory. */
static bool
there_is(const char *what)
{
	char	cmd[256];

	snprintf(cmd, sizeof(cmd), "ls -d %s/%s > /dev/null 2>&1", dir, what);
	return (system(cmd) == 0);
}

/* The directory that connect made here, from ssh's arguments. */
static const char *
trace(void)
{
	static char	 path[64];
	const char	*s = strstr(said("ssh.args"), "/tmp/swm-console.");

	if (s == NULL)
		errx(1, "connect made no directory");
	snprintf(path, sizeof(path), "%.*s", (int)strlen(
	    "/tmp/swm-console.XXXXXX"), s);
	return (path);
}

static bool
no_trace(void)
{
	return (access(trace(), F_OK) == -1);
}

/* The console there has a socket, and no other user may use it. */
static bool
private_socket(void)
{
	char		 path[128];
	struct stat	 sb;
	FILE		*fp;
	bool		 ok;

	snprintf(path, sizeof(path), "ls %s/swm-console.*.sock", dir);
	if ((fp = popen(path, "r")) == NULL)
		err(1, "popen");
	ok = fscanf(fp, "%127s", path) == 1 && stat(path, &sb) == 0 &&
	    S_ISSOCK(sb.st_mode) && (sb.st_mode & 077) == 0;
	pclose(fp);
	return (ok);
}

static bool
gone(const char *what)
{
	int64_t	end = now_ms() + WAIT;

	while (there_is(what)) {
		if (now_ms() > end)
			return (false);
		usleep(20000);
	}
	return (true);
}

/* One command here has the desktop of another machine. */
static void
test_connect(void)
{
	struct page	 p;
	char		 hostile[128], cmd[64];
	pid_t		 pid, wm;
	int		 in, st;

	wm = lock_desktop("1", "", &in);
	ssh_start(getenv("PATH"));

	pid = connect_page("there", NULL, NULL, &st);
	tally_check(pid == 0 && WEXITSTATUS(st) == 1 && no_trace() &&
	    strstr(said("connect.log"), "2 desktops: name one") != NULL,
	    "connect says what the console there says");
	pid = connect_page("there", "attach", "wayland-1", &st);
	tally_check(pid != 0, "connect opens the page");
	if (pid == 0)
		errx(1, "connect: %s", said("connect.log"));
	tally_check(strstr(said("ssh.args"), token) == NULL,
	    "no program has the token in its arguments");
	tally_check(private_socket(),
	    "the console there has a socket of its user alone");
	page_open(&p);
	(void)hear(&p, WAIT);
	tally_check(p.w == 1280 && type(&p, 30, "KEY release a ", 1),
	    "the page shows the desktop, and types");
	stop(pid, &st);
	tally_check(WIFEXITED(st) && WEXITSTATUS(st) == 0 && no_trace(),
	    "a signal ends it, and it leaves no file");
	tally_check(lock_ready(NULL, 1), "the desktop locks");
	tally_check(gone("swm-console.*.sock"), "and the console there ends");
	page_close(&p);

	pid = connect_page("there", "attach", "wayland-1", &st);
	page_open(&p);
	(void)hear(&p, WAIT);
	(void)lock_alone(&p);
	unlock(&p);
	kill(pid, SIGKILL);
	stop(pid, NULL);
	/* It could not clean up. */
	snprintf(cmd, sizeof(cmd), "rm -r %s", trace());
	(void)system(cmd);
	tally_check(lock_ready(NULL, 2) && gone("swm-console.*.sock"),
	    "one that is killed ends the console there too");
	page_close(&p);

	pid = connect_page("there", "attach", "wayland-1", &st);
	(void)command("detach", "wayland-1", &st);
	if (waitpid(pid, &st, 0) == pid)
		npids--;
	tally_check(WIFEXITED(st) && WEXITSTATUS(st) == 0 &&
	    strstr(said("connect.log"), "detached") != NULL && no_trace(),
	    "a detach there ends it");

	snprintf(hostile, sizeof(hostile), "a'b $(touch %s/bad) \"c", dir);
	pid = connect_page("there", "attach", hostile, &st);
	tally_check(pid == 0 && WEXITSTATUS(st) == 1 && !there_is("bad") &&
	    strstr(said("connect.log"), hostile) != NULL,
	    "a name goes there as it is, and no shell runs it");
	pid = connect_page("gone", NULL, NULL, &st);
	tally_check(pid == 0 && WEXITSTATUS(st) == 1 && no_trace() &&
	    strstr(said("connect.log"), "Permission denied") != NULL,
	    "a login that is refused is an error");
	close(in);
	stop(wm, &st);
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

/* --- The menu ------------------------------------------------------------ */

/* The menu's last message has the line. */
static bool
shows(struct page *p, const char *line)
{
	int64_t	end = now_ms() + WAIT;

	while (p->menu == NULL || strstr(p->menu, line) == NULL) {
		if (p->closed || now_ms() > end)
			return (false);
		(void)hear(p, 50);
	}
	return (true);
}

static void
order(struct page *p, const char *what)
{
	char	buf[80];

	say(p, buf, (size_t)snprintf(buf, sizeof(buf), "d%s", what));
}

/* The server left for the next desktop: the page finds it again. */
static bool
again(struct page *p, const char *line)
{
	int64_t	end = now_ms() + WAIT;

	while (!p->closed && now_ms() < end)
		(void)hear(p, 50);
	if (!p->closed)
		return (false);
	patient = true;
	do {
		page_close(p);
		page_open(p);
	} while (!shows(p, "who\t") && now_ms() < end);
	patient = false;
	return (shows(p, line));
}

/* From one desktop to the next, and what a lock does not allow. */
static void
test_menu(void)
{
	struct page	 p;
	char		 mine[33];
	pid_t		 pid, two, three, wm;
	unsigned int	 n;
	int		 in, st, was;

	wm = lock_desktop("1", NULL, &in);
	/* The configuration of a desktop that the menu starts. */
	put(".scrotwmos.conf", 0600, "session_default = host\n"
	    "program[lock] = %s/lock.sh\n", dir);
	pid = console("attach.log", "attach", NULL, NULL);
	(void)lock_ready(NULL, 1);
	page_open(&p);
	tally_check(shows(&p, "desk\twayland-1\naway\t\nlocked\t1\n"
	    "monitor\t1\n"), "the menu knows the desktop, and the lock");
	order(&p, "menu");
	tally_check(shows(&p, "is\twayland-0\nis\twayland-1\n"),
	    "and the others");
	say(&p, "cplanted", 8);
	order(&p, "new");
	order(&p, "end");
	order(&p, "go wayland-0");
	(void)wait_times(&p, "attach.log", "refused", 3);
	paint_for(&p, 100);
	tally_check(!p.closed && times("attach.log", "refused") == 3 &&
	    listed(&p, AWAY), "a locked one lets nobody leave for another");
	unlock(&p);
	order(&p, "menu");
	tally_check(shows(&p, "locked\t0\nmonitor\t1\nwindows\t1\n"),
	    "the password opens the menu too");
	tell(app2_in, "paste");
	tally_check(wait_times(&p, "app2.log", "\nPASTE ", 1) &&
	    times("app2.log", "\nPASTE none\n") == 1,
	    "no text went in while it was locked");
	order(&p, "lock");
	tally_check(lock_ready(&p, 2) && shows(&p, "locked\t1\n"), "lock");
	unlock(&p);

	order(&p, "go wayland-9");
	order(&p, "go wayland-0");
	tally_check(again(&p, "desk\twayland-0\n") && lock_ready(&p, 3),
	    "to another desktop, and the first one locks");
	(void)hear(&p, WAIT);
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
	tally_check(exact(&p), "whose picture is exact");
	setenv("WAYLAND_DISPLAY", "wayland-1", 1);
	order(&p, "back");
	tally_check(again(&p, "desk\twayland-0\naway\topen\n") &&
	    listed(&p, "wayland-0: HEADLESS-1"),
	    "back: it is on its monitor, and has no lock program");
	(void)shows(&p, "is\twayland-1\n");
	order(&p, "go wayland-1");
	tally_check(again(&p, "desk\twayland-1\naway\t\nlocked\t1\n") &&
	    hear(&p, WAIT) && lock_alone(&p),
	    "from there to the first one, which is locked");
	unlock(&p);
	order(&p, "back");
	tally_check(again(&p, "desk\twayland-1\naway\tback\n") &&
	    lock_ready(&p, 4) && listed(&p, "wayland-1: HEADLESS-1"),
	    "back: it is on its monitor, and locked");
	(void)shows(&p, "is\twayland-1\n");
	order(&p, "go wayland-1");
	(void)again(&p, "desk\twayland-1\naway\t\nlocked\t1\n");
	(void)hear(&p, WAIT);
	(void)lock_alone(&p);
	unlock(&p);

	was = port;
	memcpy(mine, token, sizeof(mine));
	two = console("attach2.log", "attach", NULL, NULL);
	port = was;
	memcpy(token, mine, sizeof(mine));
	tally_check(again(&p, "desk\twayland-1\naway\ttaken\n") &&
	    lock_ready(&p, 5),
	    "a second console takes it, and this page sees it no more");
	stop(two, NULL);

	n = times("lock.log", "\nLOCKED\n");
	order(&p, "new");
	tally_check(again(&p, "desk\twayland-2\naway\t\nlocked\t1\n"
	    "monitor\t0\n") && hear(&p, WAIT) && lock_alone(&p) &&
	    lock_ready(&p, n + 1),
	    "from no desktop, a new one starts locked");
	unlock(&p);
	order(&p, "new");
	tally_check(again(&p, "desk\twayland-3\naway\t\nlocked\t0\n"),
	    "from an open one, a new one is open");
	tally_check(wait_times(&p, "lock.log", "\nLOCKED\n", n + 2),
	    "and the one it left locks");
	order(&p, "end");
	tally_check(again(&p, "desk\twayland-3\naway\tended\n") &&
	    no_listener("wayland-3"), "end: it is gone");

	/* The list is a moment old: what it names may be gone. */
	(void)shows(&p, "is\twayland-2\n");
	kill(listener("wayland-2"), SIGTERM);
	(void)no_listener("wayland-2");
	order(&p, "go wayland-2");
	tally_check(again(&p, "desk\twayland-2\naway\tfailed\n"),
	    "a desktop that is gone: the page keeps its menu");

	/* A new one that no page has had yet is open: not for the next. */
	n = times("lock.log", "\nLOCKED\n");
	two = console("new.log", "new", NULL, NULL);
	three = console("attach2.log", "attach", "wayland-2", NULL);
	tally_check(wait_times(NULL, "lock.log", "\nLOCKED\n", n + 1),
	    "a new desktop locks when another console takes it");
	stop(three, NULL);
	stop(two, NULL);
	port = was;
	memcpy(token, mine, sizeof(mine));
	stop(pid, &st);
	tally_check(WIFEXITED(st) && WEXITSTATUS(st) == 0,
	    "a signal ends the console with no desktop");
	page_close(&p);
	close(in);
	stop(wm, &st);
	setenv("WAYLAND_DISPLAY", "wayland-0", 1);
}

/* The lossy frames have the colors of the lossless ones. */
static void
test_colors(void)
{
	static const char	*names[] = { "JPEG", "H.264" };
	struct page		 p;
	uint32_t		 was, is;
	int			 i, j, d, most;

	for (i = 0; i < 2; i++) {
		page_open(&p);
		(void)hear(&p, WAIT);
		(void)exact(&p);
		say2(&p, 'v', (uint32_t)i, 0);
		none(&p);
		/* A new size is a whole new picture, and so a lossy one. */
		say2(&p, 's', 1000, 600);
		while (p.w != 1000 && hear(&p, WAIT))
			;
		was = middle(&p);
		most = p.n[i == 0 ? JPEG : H264] > 0 ? 0 : 255;
		(void)exact(&p);
		is = middle(&p);
		for (j = 0; j < 24; j += 8) {
			d = (int)(was >> j & 255) - (int)(is >> j & 255);
			most = MAX(most, abs(d));
		}
		tally_check(most <= 8, "%s has the colors: %06x for %06x",
		    names[i], was & 0xffffff, is & 0xffffff);
		say2(&p, 's', OUT_W, OUT_H);
		while (p.w != OUT_W && hear(&p, WAIT))
			;
		page_close(&p);
	}
}

/* A GPU that this user may render with. */
static bool
render_node(void)
{
	char	path[32];
	int	i;

	for (i = 128; i < 192; i++) {
		snprintf(path, sizeof(path), "/dev/dri/renderD%d", i);
		if (access(path, R_OK | W_OK) == 0)
			return (true);
	}
	return (false);
}

/* swm-wl on a headless output, a console for it, and the test app. */
static pid_t
begin(int *in)
{
	char		 path[128];
	const char	*wl[] = { wl_bin, "-f", path, NULL };
	const char	*app[] = { app_bin, "-c", "3366cc", NULL };
	int64_t		 end = now_ms() + WAIT;
	FILE		*fp;
	pid_t		 pid;
	int		 i;

	snprintf(path, sizeof(path), "%s/wl.conf", dir);
	if ((fp = fopen(path, "w")) == NULL)
		err(1, "%s", path);
	fprintf(fp, "session_default = host\nwayland_output_width = %d\n"
	    "wayland_output_height = %d\nprogram[lock] = %s/none\n", OUT_W,
	    OUT_H, dir);
	fclose(fp);
	setenv("XDG_RUNTIME_DIR", dir, 1);
	setenv("HOME", dir, 1);
	setenv("WLR_BACKENDS", "headless", 1);
	setenv("WLR_HEADLESS_OUTPUTS", "1", 1);
	setenv("WLR_RENDERER", renderer, 1);
	unsetenv("DISPLAY");
	unsetenv("WAYLAND_DISPLAY");
	(void)start("wl.log", NULL, wl);
	for (i = 0;; i = (i + 1) % 10) {
		snprintf(path, sizeof(path), "%s/wayland-%d", dir, i);
		if (access(path, F_OK) == 0)
			break;
		if (now_ms() > end)
			errx(1, "swm-wl: %s", said("wl.log"));
		usleep(5000);
	}
	setenv("WAYLAND_DISPLAY", strrchr(path, '/') + 1, 1);

	pid = console("console.log", NULL, NULL, NULL);
	(void)start("app.log", in, app);
	while (strstr(said("app.log"), "MAPPED") == NULL) {
		if (now_ms() > end)
			errx(1, "wl_testapp: %s", said("app.log"));
		usleep(5000);
	}
	return (pid);
}

int
main(int argc, char **argv)
{
	char		 path[4096];
	const char	*slash;
	pid_t		 pid;
	int		 in, status;

	if (argc != 7)
		errx(1, "usage: test_console swm-wl swm-console wl_testapp "
		    "wl_test_client testkeys stream|gpu|lock|both|programs|"
		    "connect|menu|monitors");
	wl_bin = argv[1];
	console_bin = argv[2];
	app_bin = argv[3];
	client_bin = argv[4];
	keys_bin = argv[5];
	if (system("command -v grim > /dev/null && "
	    "command -v wlr-randr > /dev/null") != 0)
		tally_skip("no grim or no wlr-randr");
	if (mkdtemp(dir) == NULL)
		err(1, "mkdtemp");
	self = getpid();
	atexit(clean);
	/* new starts the swm-wl of the PATH. */
	if ((slash = strrchr(wl_bin, '/')) == NULL)
		errx(1, "%s: no path", wl_bin);
	snprintf(path, sizeof(path), "%.*s:%s", (int)(slash - wl_bin), wl_bin,
	    getenv("PATH"));
	setenv("PATH", path, 1);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGALRM, on_signal);
	alarm(LIMIT);

	if (strcmp(argv[6], "gpu") == 0) {
		if (!render_node())
			tally_skip("no render node");
		renderer = "gles2";
	}
	pid = begin(&in);
	if (strcmp(argv[6], "gpu") == 0) {
		tally_plan(10);
		test_picture();
		test_colors();
		stop(pid, &status);
		tally_check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		    "swm-console exits 0 on SIGTERM");
		return (tally_done());
	}
	if (strcmp(argv[6], "connect") == 0) {
		if (system("command -v ssh > /dev/null && "
		    "command -v ssh-keygen > /dev/null && "
		    "command -v sshd > /dev/null") != 0)
			tally_skip("no ssh or no sshd");
		tally_plan(12);
		test_connect();
		return (tally_done());
	}
	if (strcmp(argv[6], "menu") == 0) {
		tally_plan(19);
		test_menu();
		return (tally_done());
	}
	if (strcmp(argv[6], "lock") == 0) {
		tally_plan(24);
		test_lock();
		test_attach_lock();
		test_region();
		return (tally_done());
	}
	if (strcmp(argv[6], "both") == 0) {
		tally_plan(11);
		test_both();
		return (tally_done());
	}
	if (strcmp(argv[6], "monitors") == 0) {
		tally_plan(15);
		test_off();
		test_off_only();
		test_stuck();
		test_none();
		return (tally_done());
	}
	if (strcmp(argv[6], "programs") == 0) {
		tally_plan(9);
		test_programs();
		return (tally_done());
	}
	if (strcmp(argv[6], "stream") != 0)
		errx(1, "%s: no such part", argv[6]);
	tally_plan(53);
	test_access();
	test_picture();
	test_motion(in);
	test_input(in);
	test_text(in);
	stop(pid, &status);
	tally_check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
	    "swm-console exits 0 on SIGTERM");
	test_desks();
	return (tally_done());
}
