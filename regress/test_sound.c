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
 * test_sound -- a session's sound as its agent finds it, on a tree in a
 * temporary directory: what it plays on and what its root lacks
 * (bin/scrotwmd/sound.c), and a VM's PID 1 giving its card's nodes to
 * the user (guest_snd.c).  An unprivileged test cannot make a device
 * node or give a file away, so fstat says each file of the fake
 * /dev/snd is the device SND_MAJOR names, fchownat is recorded, and
 * fchmodat2 is done.
 */

#include "bin/scrotwmd/guest.h"
#include "bin/scrotwmd/guest_snd.h"
#include "bin/scrotwmd/sound.h"
#include "tally.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/un.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SND_MAJOR	116

static char	said[4096];
static int	chowns, own_fails, own_bad;

void
guest_say(const char *s)
{
	size_t	n = strlen(said);

	(void)snprintf(said + n, sizeof(said) - n, "%s", s);
}

int	__real_fstat(int, struct stat *);
int	__wrap_fstat(int, struct stat *);
int	__wrap_fchownat(int, const char *, uid_t, gid_t, int);

/* An empty file is the sound's device; one with a byte is a file. */
int
__wrap_fstat(int fd, struct stat *st)
{
	if (__real_fstat(fd, st) != 0)
		return (-1);
	if (S_ISREG(st->st_mode) && st->st_size == 0) {
		st->st_mode = S_IFCHR | (st->st_mode & 07777);
		st->st_rdev = makedev(SND_MAJOR, 0);
	}
	return (0);
}

int
__wrap_fchownat(int fd, const char *path, uid_t uid, gid_t gid, int flags)
{
	struct stat	st;

	if (own_fails) {
		errno = EPERM;
		return (-1);
	}
	chowns++;
	/* The mode first, through the descriptor, to the user named. */
	if (__real_fstat(fd, &st) != 0 || (st.st_mode & 07777) != 0600 ||
	    path[0] != '\0' || flags != AT_EMPTY_PATH || uid != 1234 ||
	    gid != 1235)
		own_bad++;
	return (0);
}

static void
mk(const char *path, const char *bytes, mode_t mode)
{
	int	fd;

	if ((fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600)) < 0 ||
	    write(fd, bytes, strlen(bytes)) != (ssize_t)strlen(bytes) ||
	    fchmod(fd, mode) != 0)
		err(1, "%s", path);
	(void)close(fd);
}

static void
dir(const char *path)
{
	if (mkdir(path, 0755) != 0)
		err(1, "%s", path);
}

static mode_t
mode(const char *path)
{
	struct stat	st;

	return (lstat(path, &st) == 0 ? st.st_mode & 07777 : 0);
}

static void
kinds(void)
{
	tally_check(sound_kind(0, "snd", "fifo") == SOUND_NONE,
	    "a session given nothing: none");
	mk("fifo", "", 0600);
	tally_check(sound_kind(0, "snd", "fifo") == SOUND_NONE,
	    "a file in the FIFO's place: none");
	if (unlink("fifo") != 0 || mkfifo("fifo", 0600) != 0)
		err(1, "fifo");
	tally_check(sound_kind(0, "snd", "fifo") == SOUND_CT,
	    "a container's FIFO");
	tally_check(sound_kind(1, "snd", "fifo") == SOUND_NONE,
	    "a guest with no /dev/snd: none, whatever its FIFO");
	dir("snd");
	mk("snd/controlC0", "", 0600);
	mk("snd/pcmC0D0c", "", 0600);
	tally_check(sound_kind(1, "snd", "fifo") == SOUND_NONE,
	    "a guest with no PCM to play on: none");
	mk("snd/pcmC0D0p", "", 0600);
	tally_check(sound_kind(1, "snd", "fifo") == SOUND_VM,
	    "a guest's card");
}

static void
lacks(void)
{
	const char	*l;

	l = sound_lacks("root");
	tally_check(l != NULL && strcmp(l, SOUND_PIPEWIRE) == 0,
	    "a root with no PipeWire: named");
	dir("root");
	dir("root/usr");
	dir("root/usr/bin");
	dir("root/usr/share");
	dir("root/usr/share/pipewire");
	mk("root" SOUND_PIPEWIRE, "x", 0755);
	mk("root" SOUND_MANAGER, "x", 0755);
	l = sound_lacks("root");
	tally_check(l != NULL && strcmp(l, SOUND_CONF) == 0,
	    "a root with no config: named");
	mk("root" SOUND_CONF, "x", 0644);
	tally_check(sound_lacks("root") == NULL, "a root with all three");
	tally_check(strstr(sound_server(SOUND_CT), "= ct }") != NULL &&
	    strstr(sound_server(SOUND_VM), "= vm }") != NULL,
	    "PipeWire told which it is");
}

static void
up(void)
{
	struct sockaddr_un	sa = { .sun_family = AF_UNIX,
				    .sun_path = "run/pipewire-0" };
	struct stat		st;
	int			s;

	dir("run");
	tally_check(!sound_up("run"), "PipeWire not started: not up");
	if ((s = socket(AF_UNIX, SOCK_STREAM, 0)) < 0 ||
	    bind(s, (struct sockaddr *)&sa, sizeof(sa)) != 0 ||
	    listen(s, 4) != 0)
		err(1, "%s", sa.sun_path);
	tally_check(sound_up("run"), "its socket takes a connection: up");
	(void)close(s);
	tally_check(lstat(sa.sun_path, &st) == 0 && S_ISSOCK(st.st_mode) &&
	    !sound_up("run"), "the socket a killed one leaves: not up");
}

static void
nodes(void)
{
	int	snd, cls;

	/* Card 0 the VMM's; card 1 a USB one. */
	dir("cls");
	dir("cls/card0");
	dir("cls/card0/device");
	dir("cls/card1");
	dir("cls/card1/device");
	if (symlink("../../bus/virtio/drivers/virtio_snd",
	    "cls/card0/device/driver") != 0 || symlink(
	    "../../bus/usb/drivers/snd-usb-audio", "cls/card1/device/driver")
	    != 0 || symlink("pcmC0D0p", "snd/pcmC0D1p") != 0)
		err(1, "symlink");
	mk("snd/controlC0", "", 0660);
	mk("snd/pcmC1D0p", "", 0640);
	mk("snd/controlC1", "", 0640);
	mk("snd/controlC2", "", 0640);
	mk("snd/timer", "", 0640);
	mk("snd/pcmC0D2p", "x", 0640);
	if ((snd = open("snd", O_RDONLY | O_DIRECTORY)) < 0 ||
	    (cls = open("cls", O_RDONLY | O_DIRECTORY)) < 0)
		err(1, "open");
	tally_check(gsnd_nodes(snd, cls, 1234, 1235) == 3 && chowns == 3 &&
	    own_bad == 0, "the VMM's card's three nodes, the user's, 0600");
	tally_check(strstr(said, "pcmC0D0p given to uid 1234, 0600") != NULL &&
	    strstr(said, "controlC0 given") != NULL &&
	    strstr(said, "pcmC0D0c given") != NULL, "each said");
	tally_check(mode("snd/pcmC1D0p") == 0640 &&
	    mode("snd/controlC1") == 0640 && strstr(said,
	    "pcmC1D0p left alone: not the VMM's card") != NULL,
	    "another card's nodes left root's, said");
	tally_check(mode("snd/controlC2") == 0640,
	    "a node of no card known left alone");
	tally_check(mode("snd/timer") == 0640 && strstr(said, "timer") == NULL,
	    "the timer is no card's: not touched");
	tally_check(strstr(said, "pcmC0D1p left alone: not a sound node") !=
	    NULL && strstr(said, "pcmC0D2p left alone: not a sound node") !=
	    NULL && mode("snd/pcmC0D2p") == 0640,
	    "a link or a file in a node's place left alone, said");
	own_fails = 1;
	said[0] = '\0';
	tally_check(gsnd_nodes(snd, cls, 1234, 1235) == 0 && strstr(said,
	    "pcmC0D0p not given: errno 1") != NULL,
	    "a refused chown gives nothing, said");
	(void)close(snd);
	(void)close(cls);
}

int
main(void)
{
	char	t[] = "/tmp/test_sound.XXXXXX", rm[sizeof(t) + 8];

	tally_plan(20);
	if (mkdtemp(t) == NULL || chdir(t) != 0)
		err(1, "%s", t);
	kinds();
	lacks();
	up();
	nodes();
	(void)snprintf(rm, sizeof(rm), "rm -r %s", t);
	if (system(rm) != 0)
		warnx("%s not removed", t);
	return (tally_done());
}
