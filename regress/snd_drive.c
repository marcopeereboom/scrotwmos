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
 * snd_drive -- the /init of check-sound's L1 (test_sound_boot.sh).  Never
 * shipped.  It does what the monitor does for a session VM's sound: the
 * boot's hold, the onboard card given its driver and its master set
 * (device_sound_onboard, mon_sound_apply), the mixer's thread
 * (mon_mix.h) on that card, the VM launched with its quiesce and hot-plug
 * sockets, its sound socket given on the slot (mon_hot_sound) and added
 * to the mixer.  The guest (l2_snd) plays a tone and powers off.  The
 * leg, from /leg:
 *
 *   play: the mix on the card: qemu's wav holds the tone;
 *   yank: the session yanked before it plays: the guest's tone still
 *      completes, on the host's clock, and the wav holds none of it;
 *   off:  the mixer with no card: the same.
 *
 * It says each step on the console, "sndinit: done" last, and powers
 * off.  Static.
 */

#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "lib/libkeys/keys.h"
#include "lib/libsession/mon_disk.h"
#include "lib/libsession/mon_mix.h"
#include "lib/libsession/mon_sound.h"
#include "lib/libsession/privsep.h"	/* device_gpu_hold */
#include "lib/libsession/session.h"

#define SD_DISK		"/dev/vda"	/* the guest's -b */
#define SD_GUEST_S	60
#define SD_GUEST_RAM	(256ULL << 20)
#define SD_SLOT		0		/* the session's mixer slot */

static void
off(void)
{
	sync();
	(void)reboot(RB_POWER_OFF);
	for (;;)
		pause();
}

static int
put(const char *path, const char *v)
{
	int	fd, rv;

	if ((fd = open(path, O_WRONLY | O_CLOEXEC)) < 0)
		return (-1);
	rv = write(fd, v, strlen(v)) == (ssize_t)strlen(v) ? 0 : -1;
	(void)close(fd);
	return (rv);
}

int
main(void)
{
	struct session_config	cfg;
	struct keys_settings	ks;
	struct timespec		ts = { 1, 0 };
	char			leg[32], err[256];
	time_t			t0;
	pid_t			pid, r;
	int			fd, st = 0, card, qz[2], hot[2], sv[2];

	(void)mkdir("/dev", 0755);
	(void)mkdir("/sys", 0755);
	(void)mkdir("/proc", 0755);
	(void)mkdir("/tmp", 01777);
	(void)mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	if ((fd = open("/dev/console", O_RDWR)) >= 0) {
		(void)dup2(fd, STDOUT_FILENO);
		(void)dup2(fd, STDERR_FILENO);
		if (fd > STDERR_FILENO)
			(void)close(fd);
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	if (mount("sysfs", "/sys", "sysfs", 0, NULL) != 0 ||
	    mount("proc", "/proc", "proc", 0, NULL) != 0 ||
	    mount("cgroup2", "/sys/fs/cgroup", "cgroup2", 0, NULL) != 0) {
		printf("sndinit: FAIL mount: %s\n", strerror(errno));
		off();
	}
	(void)put("/sys/fs/cgroup/cgroup.subtree_control",
	    "+cpu +memory +pids");
	(void)put("/proc/sys/kernel/printk", "1");
	leg[0] = '\0';
	if ((fd = open("/leg", O_RDONLY)) >= 0) {
		ssize_t	n = read(fd, leg, sizeof(leg) - 1);

		leg[n > 0 ? n : 0] = '\0';
		(void)close(fd);
	}
	leg[strcspn(leg, "\n")] = '\0';
	printf("sndinit: leg %s\n", leg);

	/* The card at full volume, not muted, as F12 would set it. */
	memset(&ks, 0, sizeof(ks));
	ks.sound = KEYS_SET_ON;
	ks.volume = KEYS_SET_VOLUME_MAX;
	ks.mute = KEYS_SET_OFF;
	/* The boot's hold, then the sound on, as the monitor does both. */
	printf("sndinit: held %d\n", device_gpu_hold("/sys", "/proc/iomem",
	    "/proc/cmdline"));
	card = mon_sound_apply("/sys", "/dev", device_sound_onboard("/sys",
	    1), &ks);
	printf("sndinit: card %d\n", card);
	if (mix_start("/dev") != 0) {
		printf("sndinit: FAIL no mixer\n");
		off();
	}
	if (strcmp(leg, "off") != 0)
		mix_card(card);

	/* The session VM, as the monitor launches one with a slot. */
	memset(&cfg, 0, sizeof(cfg));
	cfg.name = "work";
	cfg.rootfs = "/";
	cfg.daemon_path = "/tree/bin/swm-vmm";
	cfg.kind = SESSION_KIND_VM;
	cfg.net = SESSION_NET_NONE;
	cfg.seccomp = SESSION_SECCOMP_BASIC;
	cfg.session_uid = cfg.run_uid = cfg.run_gid = 500100;
	cfg.vm_ram = SD_GUEST_RAM;
	cfg.vm_vcpus = 1;
	cfg.cg_mem_max = 2 * SD_GUEST_RAM;
	cfg.bus_fd = -1;
	cfg.image = "/swmdata/images/work";
	(void)snprintf(cfg.image_node, sizeof(cfg.image_node), "%s", SD_DISK);
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, qz) != 0 ||
	    socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, hot) != 0) {
		printf("sndinit: FAIL socketpair: %s\n", strerror(errno));
		off();
	}
	cfg.qz_fd = qz[1];
	cfg.hot_fd = hot[1];
	if (session_vm_files_open(&cfg, err, sizeof(err)) != 0) {
		printf("sndinit: FAIL files: %s\n", err);
		off();
	}
	pid = session_launch(&cfg);
	session_vm_files_close(&cfg);
	(void)close(qz[1]);
	(void)close(hot[1]);
	if (pid < 0) {
		printf("sndinit: FAIL launch\n");
		off();
	}
	printf("sndinit: guest launched %d\n", (int)pid);

	/* Its sound, as monitor_sound_give gives it. */
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0 ||
	    mon_hot_sound(hot[0], sv[1]) != 0 || mix_add(SD_SLOT, sv[0]) != 0) {
		printf("sndinit: FAIL sound not given\n");
		off();
	}
	(void)close(sv[1]);
	if (strcmp(leg, "yank") == 0) {
		mix_set(SD_SLOT, 0);
		printf("sndinit: yanked %d\n", mix_get(SD_SLOT));
	}
	printf("sndinit: sound given\n");

	t0 = time(NULL);
	while ((r = waitpid(pid, &st, WNOHANG)) == 0 &&
	    time(NULL) - t0 < SD_GUEST_S)
		(void)nanosleep(&(struct timespec){ 0, 200000000 }, NULL);
	if (r == 0) {
		(void)kill(pid, SIGKILL);
		(void)waitpid(pid, &st, 0);
	}
	printf("sndinit: guest ended %s %d in %ld s\n", WIFSIGNALED(st) ?
	    "signal" : "exit", WIFSIGNALED(st) ? WTERMSIG(st) :
	    WEXITSTATUS(st), (long)(time(NULL) - t0));
	(void)session_cleanup("work");
	mix_end(SD_SLOT);
	/* The card plays out its buffer, and the mixer closes it. */
	(void)nanosleep(&ts, NULL);
	mix_card(-1);
	(void)close(qz[0]);
	(void)close(hot[0]);
	printf("sndinit: done\n");
	off();
	return (0);
}
