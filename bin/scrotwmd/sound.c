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

/* What a session's sound plays on, and the programs it runs (sound.h). */

#include "bin/scrotwmd/sound.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SOUND_SERVER(what)						\
	"exec " SOUND_PIPEWIRE " -P '{ swm.sound = " what " }' -c " SOUND_CONF

enum sound_kind
sound_kind(int guest, const char *snd, const char *fifo)
{
	struct stat	 st;
	struct dirent	*e;
	DIR		*d;
	char		 p[PATH_MAX];
	size_t		 n;
	int		 found = 0;

	if (!guest)
		return (stat(fifo, &st) == 0 && S_ISFIFO(st.st_mode) &&
		    access(fifo, W_OK) == 0 ? SOUND_CT : SOUND_NONE);
	if ((d = opendir(snd)) == NULL)
		return (SOUND_NONE);
	while (!found && (e = readdir(d)) != NULL) {
		n = strlen(e->d_name);
		if (strncmp(e->d_name, "pcmC", 4) != 0 ||
		    e->d_name[n - 1] != 'p' || snprintf(p, sizeof(p), "%s/%s",
		    snd, e->d_name) >= (int)sizeof(p))
			continue;
		found = access(p, W_OK) == 0;
	}
	(void)closedir(d);
	return (found ? SOUND_VM : SOUND_NONE);
}

const char *
sound_lacks(const char *root)
{
	static const struct {
		const char	*path;
		int		 mode;
	} need[] = {
		{ SOUND_PIPEWIRE, X_OK }, { SOUND_MANAGER, X_OK },
		{ SOUND_CONF, R_OK }
	};
	char	p[PATH_MAX];
	size_t	i;

	for (i = 0; i < sizeof(need) / sizeof(need[0]); i++)
		if (snprintf(p, sizeof(p), "%s%s", root, need[i].path) >=
		    (int)sizeof(p) || access(p, need[i].mode) != 0)
			return (need[i].path);
	return (NULL);
}

int
sound_up(const char *dir)
{
	struct sockaddr_un	sa;
	int			fd, rv;

	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	if (snprintf(sa.sun_path, sizeof(sa.sun_path), "%s/pipewire-0",
	    dir) >= (int)sizeof(sa.sun_path) || (fd = socket(AF_UNIX,
	    SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)) < 0)
		return (0);
	rv = connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0;
	(void)close(fd);
	return (rv);
}

const char *
sound_server(enum sound_kind k)
{
	return (k == SOUND_VM ? SOUND_SERVER("vm") : SOUND_SERVER("ct"));
}

/*
 * Its policy alone: no device monitor, the one sink and source are
 * PipeWire's own.
 */
const char *
sound_manager(void)
{
	return ("exec " SOUND_MANAGER " -p policy");
}
