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
 * connect: the console of another machine in a browser here.  One ssh
 * runs swm-console -u there, and has the tunnel to its socket.  Its stdin
 * is the leash: when this or the link ends, so does the console there.
 */

#include "connect.h"

#include <sys/param.h>
#include <sys/socket.h>
#include <sys/wait.h>

#include <netinet/in.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char			 dir[] = "/tmp/swm-console.XXXXXX";
static char			 ctl[sizeof(dir) + 8];
static char			 page[sizeof(dir) + 16];
static volatile sig_atomic_t	 stopped;

static void
on_signal(int sig)
{
	stopped = 1;
}

static void
clean(void)
{
	(void)unlink(page);
	(void)unlink(ctl);
	(void)rmdir(dir);
}

/* A space and s, as one word for a shell, at the end of buf. */
static void
quote(char *buf, size_t size, const char *s)
{
	size_t	n = strlen(buf);

	if (n + 4 >= size)
		errx(1, "the arguments are too long");
	buf[n++] = ' ';
	buf[n++] = '\'';
	for (; *s != '\0'; s++) {
		if (n + 6 >= size)
			errx(1, "the arguments are too long");
		if (*s == '\'') {
			memcpy(buf + n, "'\\''", 4);
			n += 4;
		} else
			buf[n++] = *s;
	}
	buf[n++] = '\'';
	buf[n] = '\0';
}

static int
free_port(void)
{
	struct sockaddr_in	sa;
	socklen_t		len = sizeof(sa);
	int			s;

	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if ((s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)) == -1 ||
	    bind(s, (struct sockaddr *)&sa, sizeof(sa)) == -1 ||
	    getsockname(s, (struct sockaddr *)&sa, &len) == -1)
		err(1, "a free port");
	close(s);
	return (ntohs(sa.sin_port));
}

/* A child; in and out are its, or -1 for ours. */
static pid_t
run(const char *const *argv, int in, int out, const sigset_t *mask)
{
	pid_t	pid;

	if ((pid = fork()) == -1)
		err(1, "fork");
	if (pid == 0) {
		signal(SIGINT, SIG_DFL);
		signal(SIGTERM, SIG_DFL);
		signal(SIGHUP, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		(void)sigprocmask(SIG_SETMASK, mask, NULL);
		if ((in != -1 && dup2(in, STDIN_FILENO) == -1) ||
		    (out != -1 && dup2(out, STDOUT_FILENO) == -1))
			_exit(127);
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		warn("%s", argv[0]);
		_exit(127);
	}
	return (pid);
}

/* The browser, in its own session: a Ctrl-C here does not end it. */
static void
open_page(const sigset_t *mask)
{
	pid_t	pid;
	int	fd;

	if ((pid = fork()) == -1)
		err(1, "fork");
	if (pid != 0)
		return;
	(void)setsid();
	signal(SIGINT, SIG_DFL);
	signal(SIGTERM, SIG_DFL);
	signal(SIGHUP, SIG_DFL);
	signal(SIGPIPE, SIG_DFL);
	(void)sigprocmask(SIG_SETMASK, mask, NULL);
	if ((fd = open("/dev/null", O_RDWR)) == -1 || dup2(fd, 0) == -1 ||
	    dup2(fd, 1) == -1 || dup2(fd, 2) == -1)
		_exit(127);
	execlp("xdg-open", "xdg-open", page, (char *)NULL);
	_exit(127);
}

/*
 * The console there listens on path: the tunnel, then the page.  The
 * token goes in a file, for the arguments of a program are no secret.
 */
static void
tunnel(const char *host, int port, const char *path, const char *token,
    const sigset_t *mask)
{
	char		 fwd[256];
	const char	*argv[] = { "ssh", "-S", ctl, "-O", "forward", "-L",
	    fwd, "--", host, NULL };
	FILE		*fp;
	pid_t		 pid;
	int		 fd, st;

	(void)snprintf(fwd, sizeof(fwd), "127.0.0.1:%d:%s", port, path);
	pid = run(argv, -1, -1, mask);
	while (waitpid(pid, &st, 0) == -1)
		if (errno != EINTR)
			err(1, "waitpid");
	if (!WIFEXITED(st) || WEXITSTATUS(st) != 0)
		errx(1, "no tunnel on port %d", port);
	if ((fd = open(page, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
	    0600)) == -1 || (fp = fdopen(fd, "w")) == NULL)
		err(1, "%s", page);
	fprintf(fp, "<!DOCTYPE html>\n<meta charset=\"utf-8\">\n"
	    "<title>swm-console</title>\n<script>location.replace("
	    "\"http://127.0.0.1:%d/#%s\")</script>\n", port, token);
	if (fclose(fp) != 0)
		err(1, "%s", page);
	open_page(mask);
	printf("If no page opens: http://127.0.0.1:%d/#%s\n"
	    "Ctrl-C stops, and the desktop locks.\n", port, token);
}

/* A line of the console there; true: it was the one that says where. */
static bool
where(const char *line, char path[108], char token[TOKEN_LEN + 1])
{
	const char	*s;

	_Static_assert(TOKEN_LEN == 32, "the format below");
	/* A profile may write before it, with no newline. */
	if ((s = strstr(line, CONNECT_MARK)) == NULL)
		return (false);
	if (sscanf(s + strlen(CONNECT_MARK), "%107s %32s", path, token) != 2 ||
	    path[0] != '/' || path[strspn(path, "abcdefghijklmnopqrstuvwxyz"
	    "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/._-")] != '\0' ||
	    strlen(token) != TOKEN_LEN ||
	    strspn(token, "0123456789abcdef") != TOKEN_LEN)
		errx(1, "the console there gives no good socket");
	return (true);
}

int
connect_to(char **argv, int port, bool verbose)
{
	static char	 there[4096], cmd[8192], line[4096];
	const char	*host = argv[0];
	const char	*ssh[] = { "ssh", "-M", "-S", ctl, "-T",
	    "-o", "ControlPersist=no", "-o", "ServerAliveInterval=15",
	    "--", host, cmd, NULL };
	char		 path[108], token[TOKEN_LEN + 1];
	struct sigaction sa;
	struct pollfd	 pf;
	sigset_t	 block, mask;
	size_t		 n = 0;
	ssize_t		 got;
	char		*nl;
	pid_t		 pid;
	bool		 shown = false;
	int		 in[2], out[2], st;

	if (port == 0)
		port = free_port();
	(void)snprintf(there, sizeof(there), "exec swm-console -u%s -p %d",
	    verbose ? " -v" : "", port);
	if (argv[1] == NULL)
		quote(there, sizeof(there), "attach");
	for (argv++; *argv != NULL; argv++)
		quote(there, sizeof(there), *argv);
	/* A login shell: the user's PATH and XDG_RUNTIME_DIR. */
	(void)snprintf(cmd, sizeof(cmd), "exec \"$SHELL\" -l -c");
	quote(cmd, sizeof(cmd), there);

	if (mkdtemp(dir) == NULL)
		err(1, "%s", dir);
	(void)snprintf(ctl, sizeof(ctl), "%s/ssh", dir);
	(void)snprintf(page, sizeof(page), "%s/page.html", dir);
	if (atexit(clean) != 0)
		err(1, "atexit");
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	(void)sigaction(SIGINT, &sa, NULL);
	(void)sigaction(SIGTERM, &sa, NULL);
	(void)sigaction(SIGHUP, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	/* They come in ppoll alone. */
	sigemptyset(&block);
	sigaddset(&block, SIGINT);
	sigaddset(&block, SIGTERM);
	sigaddset(&block, SIGHUP);
	(void)sigprocmask(SIG_BLOCK, &block, &mask);

	if (pipe2(in, O_CLOEXEC) == -1 || pipe2(out, O_CLOEXEC) == -1)
		err(1, "pipe2");
	pid = run(ssh, in[0], out[1], &mask);
	close(in[0]);
	close(out[1]);
	pf.fd = out[0];
	pf.events = POLLIN;
	while (!stopped) {
		if (ppoll(&pf, 1, NULL, &mask) == -1) {
			if (errno == EINTR)
				continue;
			err(1, "ppoll");
		}
		got = read(out[0], line + n, sizeof(line) - 1 - n);
		if (got <= 0)
			break;
		n += (size_t)got;
		line[n] = '\0';
		while ((nl = strchr(line, '\n')) != NULL) {
			*nl = '\0';
			if (!shown && where(line, path, token)) {
				tunnel(host, port, path, token, &mask);
				shown = true;
			} else
				printf("%s\n", line);
			n -= (size_t)(nl + 1 - line);
			memmove(line, nl + 1, n + 1);
		}
		if (n == sizeof(line) - 1)	/* no line of ours */
			n = 0;
	}
	close(in[1]);
	if (stopped)
		(void)kill(pid, SIGTERM);
	while (waitpid(pid, &st, 0) == -1)
		if (errno != EINTR)
			err(1, "waitpid");
	if (stopped)
		return (0);
	return (WIFEXITED(st) && WEXITSTATUS(st) == 0 && shown ? 0 : 1);
}
