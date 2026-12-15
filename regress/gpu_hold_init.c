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
 * gpu_hold_init -- the /init of check-gpu-hold's kernel (regress/
 * test_gpu_hold_boot.sh): the host kernel's config with this as its only
 * program.  It prints each PCI function's class, boot_vga, driver and
 * driver_override, runs device_gpu_hold (lib/libsession/privsep.c) as the
 * monitor does, prints them again, runs the gate (device_gpu_gate) and
 * prints each held GPU's result, its bridges, its group's members and
 * its power state before and after the gate, and the sound card the
 * kernel made, its master set by the monitor's own call (sound_master)
 * and read back, the sound turned off and on again as F12 does
 * (device_sound_onboard); then powers off.
 */

#include <sys/mount.h>
#include <sys/reboot.h>

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "lib/libsession/gpu.h"
#include "lib/libsession/mon_sound.h"
#include "lib/libsession/privsep.h"

#include <sys/ioctl.h>

#include <sound/asound.h>

static void
cat1(const char *path, char *buf, size_t len)
{
	ssize_t	r = -1;
	int	fd;

	if ((fd = open(path, O_RDONLY)) != -1) {
		r = read(fd, buf, len - 1);
		(void)close(fd);
	}
	buf[r > 0 ? r : 0] = '\0';
	buf[strcspn(buf, "\n")] = '\0';
}

static void
show(const char *when)
{
	char		 p[512], cls[32], boot[8], drv[256], ov[64];
	const char	*slash;
	struct dirent	*d;
	DIR		*dir;
	ssize_t		 n;

	if ((dir = opendir("/sys/bus/pci/devices")) == NULL)
		return;
	while ((d = readdir(dir)) != NULL) {
		if (d->d_name[0] == '.')
			continue;
		(void)snprintf(p, sizeof(p), "/sys/bus/pci/devices/%s/class",
		    d->d_name);
		cat1(p, cls, sizeof(cls));
		(void)snprintf(p, sizeof(p), "/sys/bus/pci/devices/%s/boot_vga",
		    d->d_name);
		cat1(p, boot, sizeof(boot));
		(void)snprintf(p, sizeof(p),
		    "/sys/bus/pci/devices/%s/driver_override", d->d_name);
		cat1(p, ov, sizeof(ov));
		if (strcmp(ov, "(null)") == 0)		/* none set */
			ov[0] = '\0';
		(void)snprintf(p, sizeof(p), "/sys/bus/pci/devices/%s/driver",
		    d->d_name);
		n = readlink(p, drv, sizeof(drv) - 1);
		drv[n > 0 ? n : 0] = '\0';
		slash = strrchr(drv, '/');
		printf("gpuhold: %s %s class %s boot_vga %s driver %s "
		    "override %s\n", when, d->d_name, cls, boot[0] ? boot : "-",
		    n > 0 && slash != NULL ? slash + 1 : "none",
		    ov[0] ? ov : "-");
	}
	(void)closedir(dir);
	(void)fflush(stdout);
}

/* GPU g's runtime power state into buf. */
static void
runtime(const struct dev_box *b, size_t g, char *buf, size_t len)
{
	char	p[512];

	(void)snprintf(p, sizeof(p), "/sys/bus/pci/devices/%s/power/"
	    "runtime_status", b->fn[b->g[g].fi].addr);
	cat1(p, buf, len);
}

/* Each held GPU: its gate, its row and path, bridges and group. */
static void
gates(const struct dev_box *b, char rt[][32])
{
	const struct dev_one	*o;
	const struct gpu_row	*r;
	struct gpu_pick		 pk;
	struct gpu_vm		 vm;
	struct dirent		*d;
	DIR			*dir;
	char			 p[512], now[32];
	size_t			 g, i;

	for (g = 0; g < b->ng; g++) {
		o = &b->g[g];
		if ((int)o->fi == b->disp || !b->fn[o->fi].held)
			continue;
		r = o->row[gpu_path_slot(GPU_VFIO)];
		vm.gpu = b->fn[o->fi].addr;
		vm.nctx = 0;
		vm.gfxvm = 0;
		gpu_tree(b, &vm, NULL, &pk);
		runtime(b, g, now, sizeof(now));
		printf("gpuhold: gpu %s row %s path %s first %u fails 0x%03x "
		    "unproven 0x%03x runtime %s %s\n", vm.gpu,
		    r != NULL ? gpu_state_words(r->state) : "-",
		    pk.path == GPU_VFIO ? "vfio" : pk.path == GPU_NONE ?
		    "none" : "shared", o->first, o->fails, o->unproven,
		    rt[g], now);
		for (i = 0; i < o->facts.nbr; i++)
			printf("gpuhold: gpu %s bridge %s cfg 0x%02x\n", vm.gpu,
			    o->facts.br[i].addr, o->facts.br[i].cfg);
		(void)snprintf(p, sizeof(p),
		    "/sys/kernel/iommu_groups/%d/devices", b->fn[o->fi].group);
		if ((dir = opendir(p)) == NULL)
			continue;
		while ((d = readdir(dir)) != NULL)
			if (d->d_name[0] != '.')
				printf("gpuhold: gpu %s group %d %s\n", vm.gpu,
				    b->fn[o->fi].group, d->d_name);
		(void)closedir(dir);
	}
	(void)fflush(stdout);
}

/* Whether driver drv has a PCI function bound. */
static int
bound(const char *drv)
{
	char		 p[512];
	struct dirent	*d;
	DIR		*dir;
	int		 n = 0;

	(void)snprintf(p, sizeof(p), "/sys/bus/pci/drivers/%s", drv);
	if ((dir = opendir(p)) == NULL)
		return (0);
	while ((d = readdir(dir)) != NULL)
		if (strchr(d->d_name, ':') != NULL)
			n++;
	(void)closedir(dir);
	return (n);
}

/*
 * The first sound card, or "none".  The HD Audio driver probes its
 * controller in a work item, so the card comes a moment after the bind:
 * with a function bound to it, waited for up to 10 s.
 */
static void
cards(void)
{
	char		 buf[256];
	const char	*l;
	int		 i;

	buf[0] = '\0';
	for (i = 0; bound("snd_hda_intel") && i < 100; i++) {
		cat1("/proc/asound/cards", buf, sizeof(buf));
		if (buf[0] != '\0' && strstr(buf, "no soundcards") == NULL)
			break;
		(void)usleep(100000);
	}
	if (buf[0] == '\0' || strstr(buf, "no soundcards") != NULL)
		l = "none";
	else
		for (l = buf; *l == ' '; l++)
			;
	printf("gpuhold: sound %s\n", l);
	(void)fflush(stdout);
}

/* Control name's first value on fd into *v: 0, or -1. */
static int
ctl_get(int fd, const char *name, long *v)
{
	struct snd_ctl_elem_value	val;

	memset(&val, 0, sizeof(val));
	val.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
	(void)snprintf((char *)val.id.name, sizeof(val.id.name), "%s", name);
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &val) != 0)
		return (-1);
	*v = val.value.integer.value[0];
	return (0);
}

/*
 * Card 0's master: set to 30% and muted, then 100% and not, each read
 * back.  The volume's range read for the line: its max.
 */
static void
master(void)
{
	struct snd_ctl_elem_info	info;
	long				vol, sw;
	int				fd;

	if ((fd = open("/dev/snd/controlC0", O_RDWR)) < 0) {
		printf("gpuhold: master no control node\n");
		(void)fflush(stdout);
		return;
	}
	memset(&info, 0, sizeof(info));
	info.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
	(void)snprintf((char *)info.id.name, sizeof(info.id.name),
	    "Master Playback Volume");
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) != 0) {
		printf("gpuhold: master none\n");
		(void)close(fd);
		(void)fflush(stdout);
		return;
	}
	if (sound_master(fd, 30, 1) == 0 &&
	    ctl_get(fd, "Master Playback Volume", &vol) == 0 &&
	    ctl_get(fd, "Master Playback Switch", &sw) == 0)
		printf("gpuhold: master 30 mute vol %ld of %ld switch %ld\n",
		    vol, (long)info.value.integer.max, sw);
	if (sound_master(fd, 100, 0) == 0 &&
	    ctl_get(fd, "Master Playback Volume", &vol) == 0 &&
	    ctl_get(fd, "Master Playback Switch", &sw) == 0)
		printf("gpuhold: master 100 vol %ld of %ld switch %ld\n",
		    vol, (long)info.value.integer.max, sw);
	(void)close(fd);
	(void)fflush(stdout);
}

int
main(void)
{
	const struct dev_box	*b;
	char			 rt[DEV_MAX][32];
	size_t			 g;
	int			 fd;

	(void)mount("proc", "/proc", "proc", 0, NULL);
	(void)mount("sysfs", "/sys", "sysfs", 0, NULL);
	/*
	 * The console's kernel lines off from here, so none cuts one of
	 * ours (a driver's, a GPU bound late); the boot's before it stay.
	 */
	if ((fd = open("/proc/sys/kernel/printk", O_WRONLY)) != -1) {
		(void)write(fd, "1\n", 2);
		(void)close(fd);
	}
	(void)mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	show("before");
	printf("gpuhold: held %d\n", device_gpu_hold("/sys", "/proc/iomem",
	    "/proc/cmdline"));
	(void)fflush(stdout);
	show("after");
	cards();
	if (bound("snd_hda_intel")) {
		master();
		/* F12's output off, then on again, as the monitor does. */
		(void)device_sound_onboard("/sys", 0);
		show("off");
		(void)device_sound_onboard("/sys", 1);
		show("on");
		cards();
	}
	b = device_box();
	for (g = 0; g < b->ng && g < DEV_MAX; g++)
		runtime(b, g, rt[g], sizeof(rt[g]));
	device_gpu_gate("/sys");
	gates(b, rt);
	sync();
	(void)reboot(RB_POWER_OFF);
	return (0);
}
