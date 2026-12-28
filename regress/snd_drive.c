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
 * (mon_mix.h) on that card, the VM launched with its sound socket (-a)
 * and no quiesce or hot-plug slot, as a disposable is, the monitor's end
 * added to the mixer.  The guest (l2_snd) plays a tone and powers off.  The
 * leg, from /leg:
 *
 *   play: the mix on the card: qemu's wav holds the tone;
 *   yank: the session yanked before it plays: the guest's tone still
 *      completes, on the host's clock, and the wav holds none of it;
 *   off:  the mixer with no card: the same;
 *   mic:  the play leg with the microphone on for the session: the
 *      guest records the tone qemu plays into the card's capture;
 *   ct:   a container, not a VM: its program (ct_tone) writes the tone
 *      into the FIFO bound in for its sound, as PipeWire's sink does: the
 *      wav holds it.  The microphone on for it, it reads the card's
 *      capture from its microphone FIFO;
 *   ctuser, vmuser: a real session on a real root, the disk /dev/vdb: a
 *      container's, or a VM's on the shipped guest kernel.
 *      Told to on its bus, as the compositor tells it, it runs
 *      snd_session.sh as its user, the microphone on for it, and is then
 *      stopped as the compositor stops it.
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
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "lib/libbus/bus_conn.h"
#include "lib/libbus/bus_msg.h"
#include "lib/libkeys/keys.h"
#include "lib/libsession/mon_mix.h"
#include "lib/libsession/mon_sound.h"
#include "lib/libsession/privsep.h"	/* device_gpu_hold */
#include "lib/libsession/session.h"

#define SD_DISK		"/dev/vda"	/* the guest's -b */
#define SD_GUEST_S	60
#define SD_GUEST_RAM	(256ULL << 20)
#define SD_SLOT		0		/* the session's mixer slot */
#define SD_CT_ROOT	"/srv/sndct"	/* the ct leg's container's root */
#define SD_SOUND_DIR	"/run/scrotwm-sound"
#define SD_SES_DISK	"/dev/vdb"	/* the session's root, XFS */
#define SD_SES_S	180		/* its program, and its start */
#define SD_SES_RAM	(1536ULL << 20)
#define SD_SES_CMD	"exec sh /usr/local/bin/snd_session.sh"
#define SD_AGENT	"/tree/bin/scrotwmd"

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

/* src's bytes into a new file dst, mode 0755: 0, or -1. */
static int
copy(const char *src, const char *dst)
{
	char	b[65536];
	ssize_t	n;
	int	in, out, rv = 0;

	if ((in = open(src, O_RDONLY | O_CLOEXEC)) < 0)
		return (-1);
	if ((out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
	    0755)) < 0) {
		(void)close(in);
		return (-1);
	}
	while ((n = read(in, b, sizeof(b))) > 0)
		if (write(out, b, (size_t)n) != n)
			rv = -1;
	if (n < 0)
		rv = -1;
	(void)close(in);
	(void)close(out);
	return (rv);
}

/* The container's root's fixed directories (tree_fixed_ok's) and bin. */
static int
ct_dirs(void)
{
	static const char *const d[] = { "bin", ".old_root", "proc", "sys",
	    "tmp", "var", "var/tmp", "run", "dev", "etc" };
	char	p[PATH_MAX];
	size_t	i;

	for (i = 0; i < sizeof(d) / sizeof(d[0]); i++) {
		(void)snprintf(p, sizeof(p), "%s/%s", SD_CT_ROOT, d[i]);
		if (mkdir(p, strcmp(d[i], ".old_root") == 0 ? 0700 : 0755) != 0)
			return (-1);
	}
	return (0);
}

/* What the session legs' root is given beside what make rootfs made. */
static int
ses_root(void)
{
	static const char *const f[][2] = {
		{ SD_AGENT, "/opt/scrotwmd/scrotwmd" },
		{ "/tree/share/swm.conf", "/usr/share/pipewire/swm.conf" },
		{ "/tree/bin/snd_session.sh", "/usr/local/bin/snd_session.sh" },
		{ "/tree/bin/wavpeak", "/usr/local/bin/wavpeak" },
		{ "/tree/share/t500.raw", "/usr/local/share/t500.raw" },
		{ "/tree/share/t1000.raw", "/usr/local/share/t1000.raw" }
	};
	static const char *const d[] = { "/opt/scrotwmd",
	    "/usr/share/pipewire", "/usr/local/bin", "/usr/local/share" };
	char	p[PATH_MAX];
	size_t	i;

	(void)mkdir("/srv", 0755);
	(void)mkdir(SD_CT_ROOT, 0755);
	if (mount(SD_SES_DISK, SD_CT_ROOT, "xfs", 0, NULL) != 0) {
		printf("sndinit: FAIL the root: %s\n", strerror(errno));
		return (-1);
	}
	for (i = 0; i < sizeof(d) / sizeof(d[0]); i++) {
		(void)snprintf(p, sizeof(p), "%s%s", SD_CT_ROOT, d[i]);
		(void)mkdir(p, 0755);
	}
	for (i = 0; i < sizeof(f) / sizeof(f[0]); i++) {
		(void)snprintf(p, sizeof(p), "%s%s", SD_CT_ROOT, f[i][1]);
		(void)unlink(p);
		if (copy(f[i][0], p) != 0) {
			printf("sndinit: FAIL %s: %s\n", p, strerror(errno));
			return (-1);
		}
	}
	return (0);
}

/*
 * The compositor's part on the session's bus fd: the handshake, after
 * the pixel window a VMM hands over before its guest is there, on a
 * connection of its own; the SPAWN; what the session sends read until
 * its SPAWN_DONE; SHUTDOWN.
 */
static int
ses_drive(int fd, int vm)
{
	static struct bus_conn	c;
	static struct bus_msg	m;
	struct timeval		tv = { SD_SES_S, 0 };
	int			win;

	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	if (vm) {
		bus_conn_init(&c, fd, BUS_ROLE_COMPOSITOR);
		if (bus_conn_recv_fd(&c, &m, &win) != 0) {
			printf("sndinit: FAIL no window: %s\n",
			    strerror(errno));
			return (-1);
		}
		if (win >= 0)
			(void)close(win);
	}
	bus_conn_init(&c, fd, BUS_ROLE_COMPOSITOR);
	if (bus_conn_handshake_client(&c) != 0) {
		printf("sndinit: FAIL no handshake: %s\n", strerror(errno));
		return (-1);
	}
	printf("sndinit: session up\n");
	memset(&m, 0, sizeof(m));
	m.hdr.type = BUS_MSG_SPAWN;
	m.hdr.len = sizeof(m.u.spawn);
	(void)snprintf((char *)m.u.spawn.cmd, sizeof(m.u.spawn.cmd), "%s",
	    SD_SES_CMD);
	if (bus_conn_send(&c, &m) != 0)
		return (-1);
	do {
		if (bus_conn_recv(&c, &m) != 0) {
			printf("sndinit: FAIL its program not over: %s\n",
			    strerror(errno));
			return (-1);
		}
	} while (m.hdr.type != BUS_MSG_SPAWN_DONE);
	printf("sndinit: program over 0x%llx\n",
	    (unsigned long long)m.u.spawn_done.status);
	memset(&m, 0, sizeof(m));
	m.hdr.type = BUS_MSG_SHUTDOWN;
	return (bus_conn_send(&c, &m));
}

/* pid's end waited for, s seconds, then SIGKILL; said. */
static void
guest_end(pid_t pid, int s)
{
	time_t	t0 = time(NULL);
	pid_t	r;
	int	st = 0;

	while ((r = waitpid(pid, &st, WNOHANG)) == 0 && time(NULL) - t0 < s)
		(void)nanosleep(&(struct timespec){ 0, 200000000 }, NULL);
	if (r == 0) {
		(void)kill(pid, SIGKILL);
		(void)waitpid(pid, &st, 0);
	}
	printf("sndinit: guest ended %s %d in %ld s\n", WIFSIGNALED(st) ?
	    "signal" : "exit", WIFSIGNALED(st) ? WTERMSIG(st) :
	    WEXITSTATUS(st), (long)(time(NULL) - t0));
}

/* The FIFOs of container cfg made and bound in, as monitor_sound_fifo. */
static int
ct_fifos(struct session_config *cfg)
{
	(void)mkdir("/run", 0755);
	(void)mkdir(SD_SOUND_DIR, 0711);
	(void)mkdir(SD_SOUND_DIR "/mic", 0711);
	if (mix_add_fifo(SD_SLOT, SD_SOUND_DIR "/ct", SD_SOUND_DIR "/mic/ct",
	    cfg->run_uid, cfg->run_gid) != 0) {
		printf("sndinit: FAIL no FIFO: %s\n", strerror(errno));
		return (-1);
	}
	cfg->mounts[0].src = SD_SOUND_DIR "/ct";
	cfg->mounts[0].dst = SESSION_SOUND_PATH;
	cfg->mounts[0].flags = SESSION_MOUNT_RW;
	cfg->mounts[1].src = SD_SOUND_DIR "/mic/ct";
	cfg->mounts[1].dst = SESSION_MIC_PATH;
	cfg->mounts[1].flags = SESSION_MOUNT_RW;
	cfg->nmounts = 2;
	printf("sndinit: sound given\n");
	printf("sndinit: mic %d\n", mix_mic(SD_SLOT) == 0 ? mix_mic_get() :
	    -1);
	return (0);
}

/* The ctuser leg, or with vm the vmuser leg.  0 when it ran, or -1. */
static int
ses_run(int vm)
{
	struct session_config	cfg;
	char			err[256];
	pid_t			pid;
	int			snd[2] = { -1, -1 }, rv;

	if (ses_root() != 0)
		return (-1);
	memset(&cfg, 0, sizeof(cfg));
	cfg.name = vm ? "work" : "ct";
	cfg.net = SESSION_NET_NONE;
	cfg.seccomp = SESSION_SECCOMP_BASIC;
	cfg.session_uid = cfg.run_uid = cfg.run_gid = 500200;
	cfg.cg_mem_max = 2 * SD_SES_RAM;
	cfg.bus_fd = -1;		/* the launch makes it */
	if (vm) {
		/* The guest's from here on. */
		if (umount(SD_CT_ROOT) != 0 || socketpair(AF_UNIX,
		    SOCK_SEQPACKET | SOCK_CLOEXEC, 0, snd) != 0) {
			printf("sndinit: FAIL vm: %s\n", strerror(errno));
			return (-1);
		}
		cfg.kind = SESSION_KIND_VM;
		cfg.rootfs = "/";
		cfg.daemon_path = "/tree/bin/swm-vmm";
		cfg.vm_ram = SD_SES_RAM;
		cfg.vm_vcpus = 2;
		cfg.image = "/swmdata/images/work";
		(void)snprintf(cfg.image_node, sizeof(cfg.image_node), "%s",
		    SD_SES_DISK);
		cfg.snd_fd = snd[1];
		if (session_vm_files_open(&cfg, err, sizeof(err)) != 0) {
			printf("sndinit: FAIL files: %s\n", err);
			return (-1);
		}
	} else {
		cfg.kind = SESSION_KIND_CONTAINER;
		cfg.rootfs = SD_CT_ROOT;
		cfg.daemon_path = SESSION_AGENT_PATH;
		cfg.envp[cfg.nenvp++] = "HOME=/tmp";
		if (ct_fifos(&cfg) != 0)
			return (-1);
	}
	pid = session_launch(&cfg);
	if (vm) {
		session_vm_files_close(&cfg);
		(void)close(snd[1]);
	}
	if (pid < 0) {
		printf("sndinit: FAIL launch\n");
		return (-1);
	}
	if (vm) {
		if (mix_add(SD_SLOT, snd[0]) != 0) {
			printf("sndinit: FAIL sound not given\n");
			return (-1);
		}
		printf("sndinit: sound given\n");
		printf("sndinit: mic %d\n", mix_mic(SD_SLOT) == 0 ?
		    mix_mic_get() : -1);
	}
	rv = ses_drive(cfg.bus_fd, vm);
	guest_end(pid, rv == 0 ? SD_GUEST_S : 5);
	(void)close(cfg.bus_fd);
	(void)session_cleanup(cfg.name);
	mix_end(SD_SLOT);
	return (0);
}

/*
 * The ct leg: a container whose one program, ct_tone, writes a tone into
 * its sound FIFO as PipeWire's sink would, then reads its microphone's.
 * Its root a tmpfs at SD_CT_ROOT, the program copied in; its FIFOs made
 * and bound in as monitor_sound_fifo does (mix_add_fifo, mounts at
 * SESSION_SOUND_PATH and SESSION_MIC_PATH), the microphone on for it.
 * 0 when it ran, or -1.
 */
static int
ct_run(void)
{
	struct session_config	cfg;
	static const char *const argv[] = { "/bin/ct_tone", NULL };
	pid_t			pid;

	if (mkdir("/srv", 0755) != 0 && errno != EEXIST)
		return (-1);
	(void)mkdir(SD_CT_ROOT, 0755);
	if (mount("tmpfs", SD_CT_ROOT, "tmpfs", 0, "mode=0755") != 0 ||
	    ct_dirs() != 0 ||
	    copy("/tree/bin/ct_tone", SD_CT_ROOT "/bin/ct_tone") != 0) {
		printf("sndinit: FAIL the container's root: %s\n",
		    strerror(errno));
		return (-1);
	}
	memset(&cfg, 0, sizeof(cfg));
	cfg.name = "ct";
	cfg.rootfs = SD_CT_ROOT;
	cfg.kind = SESSION_KIND_CONTAINER;
	cfg.net = SESSION_NET_NONE;
	cfg.seccomp = SESSION_SECCOMP_BASIC;
	cfg.session_uid = cfg.run_uid = cfg.run_gid = 500200;
	cfg.cg_mem_max = 64ULL << 20;
	cfg.bus_fd = -1;
	cfg.daemon_path = "/bin/ct_tone";
	cfg.argv = argv;
	if (ct_fifos(&cfg) != 0)
		return (-1);
	if ((pid = session_launch(&cfg)) < 0) {
		printf("sndinit: FAIL launch\n");
		return (-1);
	}
	printf("sndinit: container launched %d\n", (int)pid);
	guest_end(pid, SD_GUEST_S);
	(void)session_cleanup("ct");
	mix_end(SD_SLOT);
	(void)unlink(SD_SOUND_DIR "/ct");
	(void)unlink(SD_SOUND_DIR "/mic/ct");
	return (0);
}

int
main(void)
{
	struct session_config	cfg;
	struct keys_settings	ks;
	struct timespec		ts = { 1, 0 };
	char			leg[32], err[256];
	pid_t			pid;
	int			fd, card, sv[2];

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
	if (strcmp(leg, "ct") == 0) {
		if (ct_run() != 0)
			off();
		goto end;
	}
	if (strcmp(leg, "ctuser") == 0 || strcmp(leg, "vmuser") == 0) {
		if (ses_run(leg[0] == 'v') != 0)
			off();
		goto end;
	}

	/* The session VM, as the monitor launches a disposable. */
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
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) {
		printf("sndinit: FAIL socketpair: %s\n", strerror(errno));
		off();
	}
	cfg.snd_fd = sv[1];
	if (session_vm_files_open(&cfg, err, sizeof(err)) != 0) {
		printf("sndinit: FAIL files: %s\n", err);
		off();
	}
	pid = session_launch(&cfg);
	session_vm_files_close(&cfg);
	(void)close(sv[1]);
	if (pid < 0) {
		printf("sndinit: FAIL launch\n");
		off();
	}
	printf("sndinit: guest launched %d\n", (int)pid);

	/* Its sound, as monitor_sound_give gives it. */
	if (mix_add(SD_SLOT, sv[0]) != 0) {
		printf("sndinit: FAIL sound not given\n");
		off();
	}
	if (strcmp(leg, "yank") == 0) {
		mix_set(SD_SLOT, 0);
		printf("sndinit: yanked %d\n", mix_get(SD_SLOT));
	}
	if (strcmp(leg, "mic") == 0)
		printf("sndinit: mic %d\n", mix_mic(SD_SLOT) == 0 ?
		    mix_mic_get() : -1);
	printf("sndinit: sound given\n");

	guest_end(pid, SD_GUEST_S);
	(void)session_cleanup("work");
	mix_end(SD_SLOT);
end:
	/* The card plays out its buffer, and the mixer closes it. */
	(void)nanosleep(&ts, NULL);
	mix_card(-1);
	printf("sndinit: done\n");
	off();
	return (0);
}
