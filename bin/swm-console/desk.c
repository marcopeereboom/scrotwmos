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

#include "desk.h"
#include "outputs.h"
#include "remote.h"

#include <sys/param.h>
#include <sys/stat.h>

#include <dirent.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "swm-remote-v1-client.h"
#include "wlr-output-management-unstable-v1-client.h"

#define ANSWER_MS	2000		/* a compositor that hangs is none */
#define MOVE_MS		10000		/* real monitors take their time */
#define START_MS	15000		/* swm-wl from exec to its socket */

static int64_t
now_ms(void)
{
	struct timespec	ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* --- One connection ------------------------------------------------------- */

static int	answered;
static bool	answer;

static void
moved(bool ok)
{
	answered = 1;
	answer = ok;
}

static void
global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
    uint32_t ver)
{
	if (strcmp(iface, zwlr_output_manager_v1_interface.name) == 0)
		outputs_bind(r, name, NULL);
	else if (strcmp(iface, swm_remote_v1_interface.name) == 0)
		remote_bind(r, name, ver, moved);
}

static void
global_remove(void *d, struct wl_registry *r, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = {
	.global = global,
	.global_remove = global_remove,
};

volatile sig_atomic_t	 stopped;

/* Events until *done, for ms at most. */
static bool
wait_for(struct wl_display *dpy, const int *done, int ms)
{
	struct pollfd	pf = { .fd = wl_display_get_fd(dpy), .events = POLLIN };
	int64_t		end = now_ms() + ms, left;

	while (!*done) {
		if (stopped)
			exit(0);
		if (wl_display_dispatch_pending(dpy) == -1)
			return (false);
		if (*done)
			break;
		if (wl_display_flush(dpy) == -1 && errno != EAGAIN)
			return (false);
		if ((left = end - now_ms()) <= 0)
			return (false);
		if (poll(&pf, 1, (int)left) > 0 &&
		    wl_display_dispatch(dpy) == -1)
			return (false);
	}
	return (true);
}

static void
synced(void *d, struct wl_callback *cb, uint32_t serial)
{
	*(int *)d = 1;
	wl_callback_destroy(cb);
}

static const struct wl_callback_listener sync_listener = { .done = synced };

static bool
roundtrip(struct wl_display *dpy)
{
	static int	done;		/* a late answer finds it */

	done = 0;
	wl_callback_add_listener(wl_display_sync(dpy), &sync_listener, &done);
	return (wait_for(dpy, &done, ANSWER_MS));
}

static void
hang_up(struct wl_display *dpy)
{
	outputs_reset();
	remote_reset();
	wl_display_disconnect(dpy);
}

/* A desktop with its outputs read, or NULL: it is no swm-wl that moves. */
static struct wl_display *
dial(const char *name)
{
	struct wl_display	*dpy;

	if ((dpy = wl_display_connect(name)) == NULL)
		return (NULL);
	wl_registry_add_listener(wl_display_get_registry(dpy),
	    &registry_listener, NULL);
	if (roundtrip(dpy) && roundtrip(dpy) &&
	    remote.output[0] != '\0')
		return (dpy);
	hang_up(dpy);
	return (NULL);
}

/* --- The desktops --------------------------------------------------------- */

const char *
desk_dir(void)
{
	const char	*rd = getenv("XDG_RUNTIME_DIR");

	if (rd == NULL || *rd != '/')
		errx(1, "XDG_RUNTIME_DIR is unset: set it to the directory "
		    "that swm-wl has");
	return (rd);
}

const char *
desk_own_dir(void)
{
	const char	*rd = desk_dir();
	struct stat	 st;

	if (stat(rd, &st) == -1)
		err(1, "%s", rd);
	if (!S_ISDIR(st.st_mode) || st.st_uid != getuid() ||
	    (st.st_mode & 077) != 0)
		errx(1, "%s: not a directory of this user alone", rd);
	return (rd);
}

static int
is_socket(const struct dirent *de)
{
	size_t	n = strlen(de->d_name);

	return (strncmp(de->d_name, "wayland-", 8) == 0 &&
	    (n < 5 || strcmp(de->d_name + n - 5, ".lock") != 0));
}

/* The names of all, sorted; the caller keeps them. */
static size_t
find_all(const char *names[MAX_DESKS])
{
	struct dirent		**de;
	struct wl_display	*dpy;
	const char		 *rd = desk_dir();
	size_t			  n = 0;
	int			  i, k;

	if ((k = scandir(rd, &de, is_socket, alphasort)) == -1)
		err(1, "%s", rd);
	for (i = 0; i < k; i++) {
		if (n < MAX_DESKS && (dpy = dial(de[i]->d_name)) != NULL) {
			hang_up(dpy);
			if ((names[n++] = strdup(de[i]->d_name)) == NULL)
				err(1, "strdup");
		}
		free(de[i]);
	}
	free(de);
	return (n);
}

int
desk_list(void)
{
	const char		*names[MAX_DESKS];
	const struct head	*h;
	struct wl_display	*dpy;
	size_t			 n = find_all(names), i, k;

	for (i = 0; i < n; i++) {
		if ((dpy = dial(names[i])) == NULL)
			continue;
		printf("%s:", names[i]);
		for (k = 0; (h = outputs_get(k)) != NULL; k++) {
			if (!h->enabled)
				continue;
			printf(" %s %dx%d", strcmp(h->name, remote.output) ==
			    0 ? "remote" : h->name, h->w, h->h);
		}
		printf("\n");
		hang_up(dpy);
	}
	if (n == 0)
		warnx("no desktop in %s", desk_dir());
	return (n == 0);
}

const char *
desk_pick(const char *name)
{
	const char		*names[MAX_DESKS];
	struct wl_display	*dpy;
	size_t			 n;

	if (name == NULL && ((name = getenv("WAYLAND_DISPLAY")) == NULL ||
	    *name == '\0')) {
		if ((n = find_all(names)) == 0)
			errx(1, "no desktop in %s", desk_dir());
		if (n > 1)
			errx(1, "%zu desktops: name one that swm-console ls "
			    "prints", n);
		return (names[0]);
	}
	if ((dpy = dial(name)) == NULL)
		errx(1, "%s: no desktop that moves", name);
	hang_up(dpy);
	return (name);
}

static void
move(struct wl_display *dpy, const char *name, bool away)
{
	answered = 0;
	remote_move(away);
	if (!wait_for(dpy, &answered, MOVE_MS))
		errx(1, "%s: no answer", name);
	if (!answer)
		errx(1, away ? "%s: the desktop does not move" :
		    "%s: no monitor comes on", name);
}

static void
global_remote(void *d, struct wl_registry *r, uint32_t name,
    const char *iface, uint32_t ver)
{
	if (strcmp(iface, swm_remote_v1_interface.name) == 0)
		remote_bind(r, name, ver, moved);
}

static const struct wl_registry_listener remote_listener = {
	.global = global_remote,
	.global_remove = global_remove,
};

void
desk_attach(struct wl_display *dpy, const char *name)
{
	struct wl_registry	*r = wl_display_get_registry(dpy);

	wl_registry_add_listener(r, &remote_listener, NULL);
	if (!roundtrip(dpy) || !roundtrip(dpy) || remote.output[0] == '\0')
		errx(1, "%s: no desktop that moves", name);
	move(dpy, name, true);
	wl_registry_destroy(r);
}

void
desk_detach(const char *name)
{
	struct wl_display	*dpy;

	if ((dpy = dial(name)) == NULL)
		errx(1, "%s: no desktop that moves", name);
	move(dpy, name, false);
	hang_up(dpy);
}

/*
 * swm-wl -d for argv[0], then what the user gave it: its log is fd, and
 * it says on 3, a copy of ready, when it is up.
 */
static void
run_wm(char **argv, int fd, int ready)
{
	static char	 backend[] = "WLR_BACKENDS=headless";
	static char	 monitors[] = "WLR_HEADLESS_OUTPUTS=0";
	const char	*drop[] = { "DISPLAY=", "WAYLAND_DISPLAY=",
	    "WAYLAND_SOCKET=", "WLR_BACKENDS=", "WLR_HEADLESS_OUTPUTS=" };
	char		**args, **envs;
	size_t		 i, k, n = 0;
	int		 null;

	for (i = 0; argv[i] != NULL; i++)
		;
	if ((args = calloc(i + 4, sizeof(*args))) == NULL)
		err(1, "calloc");
	args[0] = (char *)(uintptr_t)"swm-wl";
	args[1] = (char *)(uintptr_t)"-d";
	args[2] = (char *)(uintptr_t)"-r";
	args[3] = (char *)(uintptr_t)"3";
	memcpy(args + 4, argv + 1, (i - 1) * sizeof(*args));

	for (i = 0; environ[i] != NULL; i++)
		;
	if ((envs = calloc(i + 3, sizeof(*envs))) == NULL)
		err(1, "calloc");
	for (i = 0; environ[i] != NULL; i++) {
		for (k = 0; k < sizeof(drop) / sizeof(*drop); k++)
			if (strncmp(environ[i], drop[k], strlen(drop[k])) ==
			    0)
				break;
		if (k == sizeof(drop) / sizeof(*drop))
			envs[n++] = environ[i];
	}
	envs[n++] = backend;
	envs[n] = monitors;

	/* Its own session: it outlives this, and the login. */
	(void)setsid();
	signal(SIGPIPE, SIG_DFL);
	signal(SIGINT, SIG_DFL);
	signal(SIGTERM, SIG_DFL);
	if ((null = open("/dev/null", O_RDONLY)) == -1)
		err(1, "/dev/null");
	if (dup2(null, STDIN_FILENO) == -1 || dup2(fd, STDOUT_FILENO) == -1 ||
	    dup2(fd, STDERR_FILENO) == -1 ||
	    (ready == 3 ? fcntl(3, F_SETFD, 0) : dup2(ready, 3)) == -1 ||
	    close_range(4, ~0U, 0) == -1)
		err(1, "swm-wl's descriptors");
	execvpe("swm-wl", args, envs);
	err(127, "swm-wl");
}

const char *
desk_new(char **argv)
{
	static char	 name[64];
	struct pollfd	 pf;
	char		 log[PATH_MAX], to[PATH_MAX];
	int64_t		 end = now_ms() + START_MS, left;
	size_t		 n = 0;
	ssize_t		 got;
	pid_t		 pid;
	int		 fd, p[2];

	(void)snprintf(log, sizeof(log), "%s/swm-console.%d.log",
	    desk_own_dir(), (int)getpid());
	if ((fd = open(log, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
	    0600)) == -1)
		err(1, "%s", log);
	if (pipe2(p, O_CLOEXEC) == -1)
		err(1, "pipe2");
	if ((pid = fork()) == -1)
		err(1, "fork");
	if (pid == 0)
		run_wm(argv, fd, p[1]);
	close(fd);
	close(p[1]);

	/* Its display's name, a line, once it takes clients. */
	pf.fd = p[0];
	pf.events = POLLIN;
	while (n == 0 || name[n - 1] != '\n') {
		if (stopped) {
			(void)kill(pid, SIGTERM);
			exit(0);
		}
		if ((left = end - now_ms()) <= 0) {
			(void)kill(pid, SIGTERM);
			errx(1, "swm-wl does not start: see %s", log);
		}
		if (poll(&pf, 1, (int)left) <= 0)
			continue;
		if ((got = read(p[0], name + n, sizeof(name) - n)) <= 0)
			errx(1, "swm-wl ended: its reason is in %s", log);
		n += (size_t)got;
		if (n == sizeof(name))
			errx(1, "swm-wl gives no name: see %s", log);
	}
	name[n - 1] = '\0';
	close(p[0]);
	/* By the desktop's name, over the log of the last one of it. */
	(void)snprintf(to, sizeof(to), "%s/swm-console.%s.log",
	    desk_dir(), name);
	if (rename(log, to) == -1)
		err(1, "%s", to);
	(void)snprintf(log, sizeof(log), "%s", to);
	printf("desktop %s, its log %s\n", name, log);
	return (name);
}
