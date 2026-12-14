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
 * egpu_wipe -- the measure of an eGPU's wipe, on the host, as root: one
 * wipe VM started as the monitor starts it, its config session_wipe_set's
 * and its argv session_bus_argv's, the monitor's own; the card's group
 * given whole: /dev/vfio/vfio, the group and /dev/kvm opened here,
 * RLIMIT_MEMLOCK the guest's RAM, the VMM run as uid 1000.  The kernel
 * is the signed disposable-gpu-nonet blob with its digest, the initramfs
 * the card family's gpu-fw archive with its digest.  The seed is new
 * from getrandom; least is the floor the VMM holds the proof to, in
 * bytes (1 to read the guest's own count alone).  Every function of the
 * group is on vfio-pci already, put there by hand: this program never
 * binds, unbinds or resets a function itself.  Its lines are stamped
 * from the exec; the guest's "wipe: N MiB of a heap of H MiB filled and
 * read back" is the measure of the card's floor.  The VMM is killed past
 * MON_WIPE_DEADLINE_MS, as the monitor kills it.  The exit is 0 only
 * when the VMM's is VMM_EXIT_WIPED.
 */

#include <sys/random.h>
#include <sys/resource.h>
#include <sys/wait.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "kernel/wipe.h"
#include "lib/libsession/mon_wipe.h"
#include "lib/libsession/session.h"
#include "vmm/vmm_exit.h"

#define EW_UID		1000		/* the VMM's user */

static long
now_ms(void)
{
	struct timespec	ts;

	(void)clock_gettime(CLOCK_MONOTONIC, &ts);
	return (ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

/* The group of addr from its sysfs link; -1 when it has none. */
static int
group_of(const char *addr)
{
	char	path[PATH_MAX], link[PATH_MAX], *p;
	ssize_t	n;

	(void)snprintf(path, sizeof(path),
	    "/sys/bus/pci/devices/%s/iommu_group", addr);
	if ((n = readlink(path, link, sizeof(link) - 1)) <= 0)
		return (-1);
	link[n] = '\0';
	if ((p = strrchr(link, '/')) == NULL)
		return (-1);
	return (atoi(p + 1));
}

/* Whether addr's driver is vfio-pci: 1 or 0. */
static int
on_vfio(const char *addr)
{
	char	path[PATH_MAX], link[PATH_MAX], *p;
	ssize_t	n;

	(void)snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/driver",
	    addr);
	if ((n = readlink(path, link, sizeof(link) - 1)) <= 0)
		return (0);
	link[n] = '\0';
	p = strrchr(link, '/');
	return (p != NULL && strcmp(p + 1, "vfio-pci") == 0);
}

static void
usage(void)
{
	fprintf(stderr, "usage: egpu_wipe vmm fns blob blob-sha256 gpufw "
	    "gpufw-sha256 least\n");
	exit(2);
}

int
main(int argc, char *argv[])
{
	struct session_config	 cfg;
	struct pollfd		 pfd;
	struct rlimit		 rl;
	uint8_t			 seed[WIPE_SEED];
	char			 path[64], buf[8192], line[1024], fn[16];
	char			 argbuf[SESSION_ARGBUF_MAX];
	char			*av[SESSION_ARGV_MAX], *fns, *s, *end;
	unsigned long long	 least;
	size_t			 off = 0, i, len;
	ssize_t			 n;
	long			 t0;
	pid_t			 pid;
	int			 grp, p[2], st, killed = 0;

	if (argc != 8)
		usage();
	errno = 0;
	least = strtoull(argv[7], &end, 10);
	if (argv[7][0] < '0' || argv[7][0] > '9' || *end != '\0' ||
	    errno != 0 || least == 0)
		errx(2, "%s: not a floor in bytes", argv[7]);
	/* Every function on vfio-pci, all in one group. */
	if ((fns = strdup(argv[2])) == NULL)
		err(2, "strdup");
	grp = -1;
	for (s = fns; s != NULL; ) {
		len = strcspn(s, ",");
		if (len >= sizeof(fn))
			errx(2, "%s: not a function list", argv[2]);
		memcpy(fn, s, len);
		fn[len] = '\0';
		if (!on_vfio(fn))
			errx(2, "%s: not on vfio-pci", fn);
		if (grp == -1)
			grp = group_of(fn);
		if (grp < 0 || group_of(fn) != grp)
			errx(2, "%s: not in one IOMMU group", fn);
		s = s[len] == ',' ? s + len + 1 : NULL;
	}
	free(fns);
	if (getrandom(seed, sizeof(seed), 0) != (ssize_t)sizeof(seed))
		err(2, "getrandom");
	session_wipe_set(&cfg, argv[1], seed, least);
	(void)snprintf(path, sizeof(path), "/dev/vfio/%d", grp);
	if ((cfg.vfio_container = open("/dev/vfio/vfio", O_RDWR)) < 0 ||
	    (cfg.vfio_group[0] = open(path, O_RDWR)) < 0 ||
	    (cfg.kvm_fd = open("/dev/kvm", O_RDWR)) < 0 ||
	    (cfg.kernel_fd = open(argv[3], O_RDONLY)) < 0 ||
	    (cfg.initrd_fd = open(argv[5], O_RDONLY)) < 0 || pipe(p) != 0)
		err(2, "open");
	if (strlcpy(cfg.kernel_hash, argv[4], sizeof(cfg.kernel_hash)) >=
	    sizeof(cfg.kernel_hash) || strlcpy(cfg.initrd_hash, argv[6],
	    sizeof(cfg.initrd_hash)) >= sizeof(cfg.initrd_hash))
		errx(2, "a digest too long");
	cfg.vfio_fns = argv[2];
	if (session_bus_argv(&cfg, av, argbuf, sizeof(argbuf)) != 0)
		errx(2, "the VMM's argv does not fit");
	for (i = 0; av[i] != NULL; i++)
		printf("%s%s", i == 0 ? "argv: " : " ", av[i]);
	printf("\n");
	printf("group %d fns %s\n", grp, argv[2]);
	(void)fflush(stdout);
	t0 = now_ms();
	if ((pid = fork()) == 0) {
		rl.rlim_cur = rl.rlim_max = cfg.vm_ram;
		if (setrlimit(RLIMIT_MEMLOCK, &rl) != 0 ||
		    setgroups(0, NULL) != 0 || setgid(EW_UID) != 0 ||
		    setuid(EW_UID) != 0)
			_exit(126);
		(void)dup2(p[1], STDOUT_FILENO);
		(void)dup2(p[1], STDERR_FILENO);
		(void)close(p[0]);
		(void)close(p[1]);
		execv(argv[1], av);
		_exit(127);
	}
	if (pid < 0)
		err(2, "fork");
	(void)close(p[1]);
	(void)close(cfg.vfio_container);
	(void)close(cfg.vfio_group[0]);
	(void)close(cfg.kvm_fd);
	(void)close(cfg.kernel_fd);
	(void)close(cfg.initrd_fd);
	pfd.fd = p[0];
	pfd.events = POLLIN;
	for (;;) {
		if (!killed && now_ms() - t0 > MON_WIPE_DEADLINE_MS) {
			printf("past %d ms: killed\n", MON_WIPE_DEADLINE_MS);
			(void)kill(pid, SIGKILL);
			killed = 1;
		}
		if (poll(&pfd, 1, 1000) <= 0)
			continue;
		if ((n = read(p[0], buf + off, sizeof(buf) - 1 - off)) <= 0)
			break;
		off += (size_t)n;
		buf[off] = '\0';
		while ((i = strcspn(buf, "\n")) < off) {
			len = i < sizeof(line) - 1 ? i : sizeof(line) - 1;
			memcpy(line, buf, len);
			line[len] = '\0';
			memmove(buf, buf + i + 1, off - i - 1);
			off -= i + 1;
			buf[off] = '\0';
			printf("%ld ms | %s\n", now_ms() - t0, line);
			(void)fflush(stdout);
		}
		if (off == sizeof(buf) - 1)
			off = 0;
	}
	(void)close(p[0]);
	if (waitpid(pid, &st, 0) != pid)
		err(2, "waitpid");
	printf("exit %d after %ld ms: %s\n", WIFEXITED(st) ? WEXITSTATUS(st) :
	    128 + WTERMSIG(st), now_ms() - t0, !killed && WIFEXITED(st) &&
	    WEXITSTATUS(st) == VMM_EXIT_WIPED ? "wiped" : "not wiped");
	return (!killed && WIFEXITED(st) &&
	    WEXITSTATUS(st) == VMM_EXIT_WIPED ? 0 : 1);
}
