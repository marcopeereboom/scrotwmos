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
 * test_firmware -- the installer's pick of the machine's firmware
 * (installer/firmware.c): the names the device table's drivers want for
 * the devices under a sysfs, each once, and only the ones
 * keys_firmware_rec takes, or a pattern a driver declares; the sound
 * functions' subsystem ids; the families of Intel Wi-Fi, SOF and the
 * amps; the package each comes from; this
 * CPU's early microcode from /proc/cpuinfo's text; the list a pick was
 * made of; and whole picks from a repository made here, the next one
 * fetched only when that list is not the same.
 */

#include "installer/firmware.h"
#include "lib/libkeys/keys.h"
#include "tally.h"

#include <err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


/*
 * The table the tests pick by, firmware.c's firmware_map: r8169 claims one
 * NIC, i915 any Intel display controller, cfg80211 no device (every
 * machine's), tg3 a NIC this machine does not have, SOF's Meteor Lake
 * driver the PCH's audio function, the CS35L41 amps' bus driver their
 * ACPI id.  A bad name (a path out, a pattern with more than '*') is
 * said and left.
 */
static const struct fwmap_ent	t_alias[] = {
	{ "r8169", "pci:v000010ECd00008168sv*sd*bc*sc*i*" },
	{ "i915", "pci:v00008086d*sv*sd*bc03sc*i*" },
	{ "tg3", "pci:v000014E4d00001677sv*sd*bc*sc*i*" },
	{ "snd_sof_pci_intel_mtl", "pci:v00008086d00007E28sv*sd*bc*sc*i*" },
	{ "snd_hda_scodec_cs35l41_i2c", "acpi*:CSC3551:*" },
	{ NULL, NULL }
};
static const struct fwmap_ent	t_fw[] = {
	{ "cfg80211", "regulatory.db" },
	{ "cfg80211", "regulatory.db.p7s" },
	{ "i915", "i915/adlp_dmc.bin" },
	{ "i915", "../../init" },
	{ "r8169", "rtl_nic/rtl8168h-2.fw" },
	{ "r8169", "rtl_nic/rtl8168h-2.fw" },
	{ "tg3", "tigon/tg3.bin" },
	{ "snd_hda_scodec_cs35l41_i2c", "cirrus/cs35l41-*.wmfw" },
	{ "snd_hda_scodec_cs35l41_i2c", "cirrus/cs35l41-*.bin" },
	{ "snd_sof_pci_intel_mtl", "intel/sof-ipc4/mtl/sof-mtl.ri" },
	{ "snd_sof_pci_intel_mtl", "intel/sof-ipc4-tplg/sof-mtl-*.tplg" },
	{ "snd_sof_pci_intel_mtl", "intel/sof-ipc4-tplg/sof-mtl-?.tplg" },
	{ NULL, NULL }
};
const struct fwmap	firmware_map = { "test", t_alias, t_fw };

/*
 * A file under sys at rel, holding val, its directories made; with val
 * NULL, its directory alone.
 */
static void
mkfile(const char *sys, const char *rel, const char *val)
{
	char	path[512];
	FILE	*f;

	(void)snprintf(path, sizeof(path), "mkdir -p $(dirname %s/%s)", sys,
	    rel);
	if (system(path) != 0)
		errx(1, "%s", path);
	if (val == NULL)
		return;
	(void)snprintf(path, sizeof(path), "%s/%s", sys, rel);
	if ((f = fopen(path, "w")) == NULL || fprintf(f, "%s\n", val) < 0 ||
	    fclose(f) != 0)
		err(1, "%s", path);
}

/* A device under sys: bus/<bus>/devices/<dev>/modalias holding alias. */
static void
mkdev(const char *sys, const char *bus, const char *dev, const char *alias)
{
	char	rel[256];

	(void)snprintf(rel, sizeof(rel), "bus/%s/devices/%s/modalias", bus,
	    dev);
	mkfile(sys, rel, alias);
}

/* A PCI device's sysfs attribute, as the kernel shows it. */
static void
mkattr(const char *sys, const char *dev, const char *name, const char *val)
{
	char	rel[256];

	(void)snprintf(rel, sizeof(rel), "bus/pci/devices/%s/%s", dev, name);
	mkfile(sys, rel, val);
}

static void
test_names(void)
{
	char	 sys[] = "/tmp/test-fw-sys.XXXXXX", cmd[128], *names[8];
	int	 net[8];
	int	 n, i;

	if (mkdtemp(sys) == NULL)
		err(1, "mkdtemp");
	n = firmware_names(&firmware_map, sys, names, net, 8);
	tally_check(n == 2 && strcmp(names[0], "regulatory.db") == 0 &&
	    strcmp(names[1], "regulatory.db.p7s") == 0,
	    "names: no devices, only the drivers that claim none");
	for (i = 0; i < n; i++)
		free(names[i]);
	mkdev(sys, "pci", "0000:02:00.0",
	    "pci:v000010ECd00008168sv00001043sd0000208Fbc02sc00i00");
	mkdev(sys, "pci", "0000:00:02.0",
	    "pci:v00008086d000046A6sv00001043sd00001A13bc03sc00i00");
	mkdev(sys, "usb", "1-1", "usb:v0BDAp8153d3100dc00dsc00dp00ic02");
	mkdev(sys, "pci", "0000:00:1f.0", NULL);	/* no modalias */
	n = firmware_names(&firmware_map, sys, names, net, 8);
	tally_check(n == 4 && strcmp(names[0], "regulatory.db") == 0 &&
	    strcmp(names[1], "regulatory.db.p7s") == 0 &&
	    strcmp(names[2], "i915/adlp_dmc.bin") == 0 &&
	    strcmp(names[3], "rtl_nic/rtl8168h-2.fw") == 0,
	    "names: each present driver's, once; tg3's NIC absent; a path "
	    "out left");
	for (i = 0; i < n; i++)
		free(names[i]);
	/*
	 * tg3's NIC, which the boot holds for the net VM (pci-stub): the
	 * net VM takes this set, so its firmware is wanted all the same.
	 */
	mkdev(sys, "pci", "0000:03:00.0",
	    "pci:v000014E4d00001677sv00001043sd00001A13bc02sc00i00");
	mkattr(sys, "0000:03:00.0", "driver_override", "pci-stub");
	mkattr(sys, "0000:03:00.0", "class", "0x020000");
	n = firmware_names(&firmware_map, sys, names, net, 8);
	tally_check(n == 5 && strcmp(names[3], "rtl_nic/rtl8168h-2.fw") == 0 &&
	    strcmp(names[4], "tigon/tg3.bin") == 0,
	    "names: a NIC the boot holds is the net VM's: its firmware wanted");
	tally_check(n == 5 && net[3] && net[4] && !net[0] && !net[1] &&
	    !net[2], "names: a network card's (class 02) marked for the net "
	    "VM; the display GPU's and the machine's not");
	for (i = 0; i < n; i++)
		free(names[i]);
	/*
	 * The rule, not the mark: a GPU that is not the display GPU
	 * (boot_vga) wants none, held or not, as on a host that drives its
	 * own; the display GPU's is wanted; with no display GPU, every
	 * GPU's.
	 */
	mkattr(sys, "0000:00:02.0", "class", "0x030000");
	mkattr(sys, "0000:00:02.0", "boot_vga", "0");
	mkdev(sys, "pci", "0000:01:00.0",
	    "pci:v000010DEd000028B0sv000010DEsd00001870bc03sc00i00");
	mkattr(sys, "0000:01:00.0", "class", "0x030000");
	mkattr(sys, "0000:01:00.0", "boot_vga", "1");
	n = firmware_names(&firmware_map, sys, names, net, 8);
	tally_check(n == 4 && strcmp(names[2], "rtl_nic/rtl8168h-2.fw") == 0,
	    "names: a GPU that is not the display GPU wants none, unmarked");
	for (i = 0; i < n; i++)
		free(names[i]);
	mkattr(sys, "0000:00:02.0", "boot_vga", "1");
	mkattr(sys, "0000:01:00.0", "boot_vga", "0");
	n = firmware_names(&firmware_map, sys, names, net, 8);
	tally_check(n == 5 && strcmp(names[2], "i915/adlp_dmc.bin") == 0,
	    "names: the display GPU's firmware is wanted");
	for (i = 0; i < n; i++)
		free(names[i]);
	mkattr(sys, "0000:00:02.0", "boot_vga", "0");
	n = firmware_names(&firmware_map, sys, names, net, 8);
	tally_check(n == 5 && strcmp(names[2], "i915/adlp_dmc.bin") == 0,
	    "names: no display GPU: none held, as the monitor releases every "
	    "GPU");
	for (i = 0; i < n; i++)
		free(names[i]);
	n = firmware_names(&firmware_map, sys, names, net, 3);
	tally_check(n == 3, "names: at most max");
	for (i = 0; i < n; i++)
		free(names[i]);
	(void)snprintf(cmd, sizeof(cmd), "rm -rf %s", sys);
	if (system(cmd) != 0)
		errx(1, "%s", cmd);
}

static void
test_pkg(void)
{
	tally_check(strcmp(firmware_pkg("regulatory.db"),
	    "wireless-regdb") == 0 &&
	    strcmp(firmware_pkg("i915/adlp_dmc.bin"),
	    "linux-firmware-intel") == 0 &&
	    strcmp(firmware_pkg("amdgpu/x.bin"), "linux-firmware-amd") == 0 &&
	    strcmp(firmware_pkg("nvidia/x"), "linux-firmware-nvidia") == 0 &&
	    strcmp(firmware_pkg("brcm/x"), "linux-firmware-broadcom") == 0 &&
	    strcmp(firmware_pkg("rtl_nic/rtl8168h-2.fw"),
	    "linux-firmware-network") == 0 &&
	    strcmp(firmware_pkg("intel/sof-ipc4/mtl/sof-mtl.ri"),
	    "sof-firmware") == 0 &&
	    strcmp(firmware_pkg("intel/sof-ipc4-tplg/sof-mtl-*.tplg"),
	    "sof-firmware") == 0 &&
	    strcmp(firmware_pkg("intel/sof-tplg/sof-tgl-*.tplg"),
	    "sof-firmware") == 0 &&
	    strcmp(firmware_pkg("cirrus/cs35l41-*.bin"),
	    "linux-firmware") == 0 &&
	    strcmp(firmware_pkg("TAS2XXX*.bin"), "linux-firmware") == 0 &&
	    strcmp(firmware_pkg("TXNW*RCA*.bin"), "linux-firmware") == 0 &&
	    strcmp(firmware_pkg("realtek/rt1320/*.dat"),
	    "linux-firmware") == 0 &&
	    strcmp(firmware_pkg("ath10k/QCA9377/hw1.0/firmware-6.bin"),
	    "linux-firmware-network") == 0,
	    "pkg: each name's Void package, the network one by default");
}

static void
test_ignored(void)
{
	const char	*cirrus[] = { "sof-firmware", "linux-firmware" };
	const char	*amd[] = { "linux-firmware-amd" };
	char		 buf[512], small[32];

	tally_check(firmware_ignored(cirrus, 2, buf, sizeof(buf)) == 0 &&
	    strstr(buf, "ignorepkg=linux-firmware-amd\n") != NULL &&
	    strstr(buf, "ignorepkg=linux-firmware-network\n") != NULL &&
	    strstr(buf, "ignorepkg=linux-firmware-broadcom\n") != NULL &&
	    strstr(buf, "ignorepkg=alsa-ucm-conf\n") != NULL &&
	    strstr(buf, "=sof-firmware\n") == NULL &&
	    strstr(buf, "=linux-firmware\n") == NULL,
	    "ignored: an amp box fetches sof-firmware and linux-firmware, "
	    "not what they pull");
	tally_check(firmware_ignored(amd, 1, buf, sizeof(buf)) == 0 &&
	    strstr(buf, "=linux-firmware-amd\n") == NULL &&
	    strstr(buf, "ignorepkg=linux-firmware\n") != NULL,
	    "ignored: a wanted package is never ignored");
	tally_check(firmware_ignored(amd, 1, small, sizeof(small)) == -1,
	    "ignored: too small a buffer refused");
}

/*
 * Intel's Wi-Fi by family: linux 7.3 declares iwlwifi-bz-a0-fm-c0-c107;
 * a Meteor Lake laptop's BE200 is the b0 stepping, and Void's linux-firmware-network
 * (20260810) ships it c101 to c106 and a .pnvm, each zstd'd and a link to
 * intel/iwlwifi/.  Every one of those is the family's at c107; none of
 * another family, the old API numbers or a core above the declared one.
 */
static void
test_family(void)
{
	static const char		 decl[] =
	    "iwlwifi-bz-a0-fm-c0-c107.ucode";
	static const char *const	 in[] = {
		"iwlwifi-bz-b0-fm-c0-c101.ucode.zst",
		"iwlwifi-bz-b0-fm-c0-c102.ucode.zst",
		"iwlwifi-bz-b0-fm-c0-c103.ucode.zst",
		"iwlwifi-bz-b0-fm-c0-c106.ucode.zst",
		"iwlwifi-bz-b0-fm-c0.pnvm.zst",
		"iwlwifi-bz-a0-fm-c0-c107.ucode",
		"iwlwifi-bz-b0-fm-c0-c106.ucode",
	};
	static const char *const	 out[] = {
		"iwlwifi-bz-b0-fm-c0-c108.ucode.zst",	/* above the core */
		"iwlwifi-bz-b0-fm-c0-100.ucode.zst",	/* an old API number */
		"iwlwifi-bz-b0-fm-b0-c102.ucode.zst",	/* another RF step */
		"iwlwifi-bz-b0-fm4-b0-c102.ucode.zst",	/* another RF */
		"iwlwifi-gl-b0-fm-c0-c102.ucode.zst",	/* another MAC */
		"iwlwifi-bz-b0-fm-c0.pnvm.xz",		/* not zstd */
		"iwlwifi-bz-b0-fm-c0-c102.ucode.zst.zst",
		"iwlwifi-bz-b0-fm-c0-c.ucode",
		"iwlwifi-bz-b0-fm-c0-c102.ucodex",
		"iwlwifi-bz-b0-fm-c0",
		"iwlwifi-bz-",
		"rtl_nic/rtl8168h-2.fw",
	};
	size_t				 i;
	int				 ok = 1;

	for (i = 0; i < sizeof(in) / sizeof(in[0]); i++)
		if (!firmware_family(decl, in[i], NULL, 0)) {
			fprintf(stderr, "    not taken: %s\n", in[i]);
			ok = 0;
		}
	tally_check(ok, "family: a Meteor Lake laptop's BE200 files are all its declared "
	    "name's: every core up to it, its .pnvm, zstd'd or not");
	for (i = 0, ok = 1; i < sizeof(out) / sizeof(out[0]); i++)
		if (firmware_family(decl, out[i], NULL, 0)) {
			fprintf(stderr, "    taken: %s\n", out[i]);
			ok = 0;
		}
	tally_check(ok, "family: not a core above it, an old API number, "
	    "another RF or MAC, nor a torn name");
	tally_check(!firmware_family("rtl_nic/rtl8168h-2.fw",
	    "rtl_nic/rtl8168h-2.fw", NULL, 0) &&
	    !firmware_family("iwlwifi-bz-a0-fm-c0-c107",
	    "iwlwifi-bz-a0-fm-c0-c107", NULL, 0) &&
	    !firmware_family("iwlwifi-9000-pu-b0-jf-b0-46.ucode",
	    "iwlwifi-9000-pu-b0-jf-b0-46.ucode", NULL, 0),
	    "family: a name not of the core shape is no family: another "
	    "driver's, a torn one, an older Intel API name");
}

/* Whether names[0..n) is exactly want, a NULL-ended list. */
static int
names_are(char **names, int n, const char *const *want)
{
	int	i;

	for (i = 0; i < n && want[i] != NULL; i++)
		if (strcmp(names[i], want[i]) != 0)
			return (0);
	return (i == n && want[i] == NULL);
}

/*
 * Sound by family.  A Meteor Lake laptop (8086:7e28 at 00:1f.3,
 * SOF over SoundWire) with two CS35L41 amps on I2C (ACPI CSC3551) and an
 * eGPU's HDMI audio: SOF's firmware and topology patterns and the amps'
 * pattern are wanted, and its subsystem ids are the two sound
 * functions'.  A desktop board with plain HD Audio (8086:43c8, no
 * amp) wants none of it.  Of the patterns' files, SOF's are its
 * platform's in its directory; the amps' those of this box's model, by
 * its subsystem id as a word of its own: not another model's, not the
 * generic DSP firmware, not another part's.
 */
static void
test_sound(void)
{
	static const char *const	 mtl_names[] = { "regulatory.db",
	    "regulatory.db.p7s", "cirrus/cs35l41-*.wmfw",
	    "cirrus/cs35l41-*.bin",
	    "intel/sof-ipc4/mtl/sof-mtl.ri",
	    "intel/sof-ipc4-tplg/sof-mtl-*.tplg", NULL };
	static const char *const	 hda_names[] = { "regulatory.db",
	    "regulatory.db.p7s", NULL };
	static const char		 tplg[] =
	    "intel/sof-ipc4-tplg/sof-mtl-*.tplg";
	static const char		 amp[] = "cirrus/cs35l41-*.bin";
	static const char *const	 tplg_in[] = {
		"intel/sof-ipc4-tplg/sof-mtl-rt713-l0-rt1316-l12.tplg",
		"intel/sof-ipc4-tplg/sof-mtl-rt713-l0-rt1316-l12.tplg.zst",
		"intel/sof-ipc4-tplg/sof-mtl-dmic-2ch-id2.tplg",
	};
	static const char *const	 tplg_out[] = {
		"intel/sof-ipc4-tplg/sof-arl-rt711-l0.tplg",	/* Arrow Lake */
		"intel/sof-tplg/sof-mtl-rt713-l0.tplg",		/* IPC3's */
		"intel/sof-ipc4-tplg/x/sof-mtl-rt713-l0.tplg",	/* below */
		"intel/sof-ipc4-tplg/sof-mtl-rt713-l0.tplg.xz",
		"intel/sof-ipc4-tplg/sof-mtl-*.tplg",
	};
	static const char *const	 amp_in[] = {
		"cirrus/cs35l41-dsp1-spk-prot-10280c4b.bin",
		"cirrus/cs35l41-dsp1-spk-prot-10280c4b-l0.bin.zst",
		"cirrus/cs35l41-dsp1-spk-prot-10280c4b-spkid1-r0.bin",
		"cirrus/cs35l41-dsp1-spk-prot.bin",		/* generic */
	};
	static const char *const	 amp_out[] = {
		"cirrus/cs35l41-dsp1-spk-prot-10280c4c-l0.bin",	/* model */
		"cirrus/cs35l41-dsp1-spk-prot-110280c4b-l0.bin",
		"cirrus/cs35l41-dsp1-spk-prot-10280c4b.wmfw",	/* not .bin */
		"cirrus/cs35l41/v6/cs35l41-dsp1-spk-prot-10280c4b.bin",
		"cirrus/cs35l56-b0-dsp1-misc-10280c4b.bin",	/* a CS35L56 */
	};
	const char	 laptop[][FIRMWARE_SSID_LEN] = { "10280c4b" };
	const char	 desktop[][FIRMWARE_SSID_LEN] = { "1458a194" };
	char		 sys[] = "/tmp/test-fw-snd.XXXXXX", cmd[128];
	char		 hda[] = "/tmp/test-fw-hda.XXXXXX", *names[8];
	char		 ssid[4][FIRMWARE_SSID_LEN];
	int		 net[8], n, i, ok;

	if (mkdtemp(sys) == NULL || mkdtemp(hda) == NULL)
		err(1, "mkdtemp");
	mkdev(sys, "pci", "0000:00:1f.3",
	    "pci:v00008086d00007E28sv00001028sd00000C4Bbc04sc01i80");
	mkdev(sys, "acpi", "CSC3551:00", "acpi:CSC3551:");
	mkdev(sys, "pci", "0000:30:00.1",
	    "pci:v000010DEd000022BAsv000010DEsd00001870bc04sc03i00");
	mkdev(sys, "pci", "0000:00:14.3",
	    "pci:v00008086d00007E40sv00008086sd00000094bc02sc80i00");
	n = firmware_names(&firmware_map, sys, names, net, 8);
	tally_check(n > 0 && names_are(names, n, mtl_names),
	    "sound: a Meteor Lake laptop with CS35L41 amps wants SOF's "
	    "firmware, its topology pattern and the amps' pattern; a "
	    "pattern with more than '*' left");
	for (i = 0; i < n; i++)
		free(names[i]);
	n = firmware_ssids(sys, ssid, 4);
	tally_check(n == 2 && strcmp(ssid[0], "10280c4b") == 0 &&
	    strcmp(ssid[1], "10de1870") == 0,
	    "sound: its subsystem ids are its sound functions', not its "
	    "NIC's");

	mkdev(hda, "pci", "0000:00:1f.3",
	    "pci:v00008086d000043C8sv00001458sd0000A194bc04sc03i00");
	n = firmware_names(&firmware_map, hda, names, net, 8);
	tally_check(n > 0 && names_are(names, n, hda_names),
	    "sound: a box with plain HD Audio and no amp wants no SOF and "
	    "no amp firmware");
	for (i = 0; i < n; i++)
		free(names[i]);
	n = firmware_ssids(hda, ssid, 4);
	tally_check(n == 1 && strcmp(ssid[0], "1458a194") == 0,
	    "sound: the plain HD Audio box's subsystem id");

	/* An amp's own _SUB and a codec's, past the PCI function's. */
	mkfile(sys, "bus/acpi/devices/CSC3551:00/sub", "17AA3878");
	mkfile(sys, "bus/acpi/devices/PNP0C0A:00/sub", "0x1028");
	mkfile(sys, "bus/hdaudio/devices/hdaudioC0D0/subsystem_id",
	    "0x10280c4b");
	mkfile(sys, "bus/hdaudio/devices/hdaudioC0D2/subsystem_id",
	    "0xe11a01b");
	n = firmware_ssids(sys, ssid, 4);
	tally_check(n == 4 && strcmp(ssid[2], "17aa3878") == 0 &&
	    strcmp(ssid[3], "0e11a01b") == 0 && firmware_family(amp,
	    "cirrus/cs35l41-dsp1-spk-prot-17aa3878-spkid0-l0.bin",
	    (const char (*)[FIRMWARE_SSID_LEN])ssid, (size_t)n),
	    "sound: an amp's own _SUB and a codec's subsystem id (the "
	    "kernel's unpadded hex), each once, a vendor-only one not; its "
	    "tuning taken");

	for (i = 0, ok = 1; i < (int)(sizeof(tplg_in) /
	    sizeof(tplg_in[0])); i++)
		if (!firmware_family(tplg, tplg_in[i], NULL, 0)) {
			printf("# %s not of %s\n", tplg_in[i], tplg);
			ok = 0;
		}
	for (i = 0; i < (int)(sizeof(tplg_out) / sizeof(tplg_out[0])); i++)
		if (firmware_family(tplg, tplg_out[i], NULL, 0)) {
			printf("# %s of %s\n", tplg_out[i], tplg);
			ok = 0;
		}
	tally_check(ok, "family: SOF's topologies are its platform's in its "
	    "directory, a SoundWire codec's too; not another platform's, "
	    "another directory's or another compression's");

	for (i = 0, ok = 1; i < (int)(sizeof(amp_in) / sizeof(amp_in[0]));
	    i++)
		if (!firmware_family(amp, amp_in[i], laptop, 1)) {
			printf("# %s not of %s\n", amp_in[i], amp);
			ok = 0;
		}
	for (i = 0; i < (int)(sizeof(amp_out) / sizeof(amp_out[0])); i++)
		if (firmware_family(amp, amp_out[i], laptop, 1)) {
			printf("# %s of %s\n", amp_out[i], amp);
			ok = 0;
		}
	tally_check(ok, "family: a CS35L41's tuning is its model's, by "
	    "subsystem id, each amp's and speaker id's, and the generic "
	    "firmware; not another model's, another file type or part");
	tally_check(firmware_family("TAS2XXX*.bin", "TAS2XXXA194.bin.zst",
	    desktop, 1) && firmware_family("TAS2XXX*.bin", "TAS2XXXA1941.bin",
	    desktop, 1) && firmware_family("TAS2XXX*.bin",
	    "TAS2XXXA194-0.bin", desktop, 1) && firmware_family("TAS2XXX*.bin",
	    "TAS2XXX1458A194-1.bin", desktop, 1) &&
	    firmware_family("TXNW*RCA*.bin", "TXNW2781RCA2.bin.zst", NULL,
	    0), "family: a TAS2781's tuning by its model's id, whole or its "
	    "device half, with a speaker id; its RCA files");
	tally_check(!firmware_family("TAS2XXX*.bin", "TAS2XXX0C94.bin",
	    desktop, 1) && !firmware_family("TAS2XXX*.bin", "TAS2XXXA194.bin",
	    NULL, 0) && !firmware_family("TAS2XXX*.bin", "TAS2XXXA19412.bin",
	    desktop, 1) && !firmware_family("TAS2XXX*.bin",
	    "ti/audio/tas2781/TAS2XXXA194.bin", desktop, 1) &&
	    !firmware_family("TXNW*RCA*.bin", "TXNW2781RCA2.fw", NULL, 0),
	    "family: no TAS2781 tuning of another model, of none, below the "
	    "top or of another type");
	tally_check(!firmware_family(amp, amp_in[0], desktop, 1) &&
	    !firmware_family(amp, amp_in[0], NULL, 0) &&
	    firmware_family(amp, amp_in[3], desktop, 1) &&
	    firmware_family(amp, amp_in[3], NULL, 0),
	    "family: another box, or one with no sound function, takes no "
	    "amp's tuning, only the generic firmware");

	(void)snprintf(cmd, sizeof(cmd), "rm -rf %s %s", sys, hda);
	if (system(cmd) != 0)
		errx(1, "%s", cmd);
}

static void
test_ucode(void)
{
	static const char	intel[] = "processor\t: 0\n"
	    "vendor_id\t: GenuineIntel\ncpu family\t: 6\nmodel\t\t: 167\n"
	    "model name\t: 11th Gen Intel(R) Core(TM) i5-11400\n"
	    "stepping\t: 1\n";
	static const char	amd[] = "vendor_id\t: AuthenticAMD\n"
	    "cpu family\t: 25\nmodel\t\t: 33\nstepping\t: 0\n";
	static const char	oldamd[] = "vendor_id\t: AuthenticAMD\n"
	    "cpu family\t: 16\nmodel\t\t: 4\nstepping\t: 2\n";
	static const char	other[] = "vendor_id\t: HygonGenuine\n"
	    "cpu family\t: 24\n";
	static const char	torn[] = "vendor_id\t: GenuineIntel\n"
	    "cpu family\t: 6\nmodel\t\t: 1x\nstepping\t: 1\n";
	const char		*pkg, *rec;
	char			 f[64];

	tally_check(firmware_ucode(intel, &pkg, f, sizeof(f), &rec) == 0 &&
	    strcmp(pkg, "intel-ucode") == 0 &&
	    strcmp(f, "intel-ucode/06-a7-01") == 0 &&
	    strcmp(rec, KEYS_FIRMWARE_UCODE_INTEL) == 0,
	    "ucode: Intel family-model-stepping, its own file; not the model "
	    "name's line");
	tally_check(firmware_ucode(amd, &pkg, f, sizeof(f), &rec) == 0 &&
	    strcmp(pkg, "linux-firmware-amd") == 0 &&
	    strcmp(f, "amd-ucode/microcode_amd_fam19h.bin") == 0 &&
	    strcmp(rec, KEYS_FIRMWARE_UCODE_AMD) == 0,
	    "ucode: AMD family 19h, its family's file");
	tally_check(firmware_ucode(oldamd, &pkg, f, sizeof(f), &rec) == 0 &&
	    strcmp(f, "amd-ucode/microcode_amd.bin") == 0,
	    "ucode: AMD before family 15h, the common file");
	tally_check(firmware_ucode(other, &pkg, f, sizeof(f), &rec) == -1 &&
	    firmware_ucode(torn, &pkg, f, sizeof(f), &rec) == -1 &&
	    firmware_ucode("", &pkg, f, sizeof(f), &rec) == -1,
	    "ucode: another vendor, a torn number, nothing: none");
}

/* A plaintext of one record more than list's when list is not NULL. */
static size_t
mkpick(uint8_t *pt, size_t cap, const char *list)
{
	size_t	len = 0, last = 0;

	if (keys_firmware_rec(pt, cap, &len, &last, KEYS_FIRMWARE_DIR
	    "regulatory.db", (const uint8_t *)"db", 2) != 0 ||
	    (list != NULL && keys_firmware_rec(pt, cap, &len, &last,
	    KEYS_FIRMWARE_DIR FIRMWARE_LIST, (const uint8_t *)list,
	    (uint32_t)strlen(list)) != 0))
		errx(1, "mkpick");
	return (len);
}

static void
test_list(void)
{
	static const char *const	v1[] = { "a-1_1", "b-2_1" };
	static const char *const	v2[] = { "a-1_1", "b-2_2" };
	static const char		ss[2][FIRMWARE_SSID_LEN] = {
					    "17aa38b4", "17aa38b5" };
	char				n0[] = "x.bin", n1[] = "y.bin";
	char				*names[] = { n0, n1 };
	char				*l, *o[5];
	uint8_t				pt[1024];
	size_t				len, i;
	int				diff = 1;

	l = firmware_list(v1, 2, names, 2, ss, 1, "intel-ucode/06-a7-01");
	o[0] = firmware_list(v2, 2, names, 2, ss, 1, "intel-ucode/06-a7-01");
	o[1] = firmware_list(v1, 2, names, 1, ss, 1, "intel-ucode/06-a7-01");
	o[2] = firmware_list(v1, 2, names, 2, ss, 2, "intel-ucode/06-a7-01");
	o[3] = firmware_list(v1, 2, names, 2, ss, 1, "intel-ucode/06-a7-02");
	o[4] = firmware_list(v1, 2, names, 2, ss, 1, NULL);
	if (l == NULL)
		errx(1, "firmware_list");
	len = mkpick(pt, sizeof(pt), l);
	tally_check(firmware_same(pt, len, l) == 1,
	    "list: the same packages, files, sound ids, microcode: the same");
	for (i = 0; i < 5; i++) {
		if (o[i] == NULL || firmware_same(pt, len, o[i]))
			diff = 0;
		free(o[i]);
	}
	tally_check(diff, "list: a new version, another file, sound id or "
	    "microcode, or none: not the same");
	tally_check(firmware_same(pt, len - 1, l) == 0 &&
	    firmware_same(pt, 0, l) == 0 &&
	    firmware_same(pt, mkpick(pt, sizeof(pt), NULL), l) == 0,
	    "list: a pick cut short, none, or one from before lists: not "
	    "the same");
	free(l);
}

/* sh -c cmd with $D the test's directory; exits when it fails. */
static void
sh(const char *cmd)
{
	if (system(cmd) != 0)
		errx(1, "%s", cmd);
}

/*
 * Whole picks, with the host's own xbps and no network: every package the
 * test's table can ask for, on any host, in a repository made here.
 */
static void
test_collect(void)
{
	char		 d[] = "/tmp/test_fw.XXXXXX", repo[64];
	uint8_t		*a = NULL, *b = NULL, *c = NULL, *e = NULL, *g = NULL;
	const uint8_t	*f;
	size_t		 al = 0, bl = 0, cl = 0, el = 0, gl = 0, n = 0;

	if (system("for c in xbps-create xbps-rindex xbps-install xbps-query; "
	    "do command -v $c || exit 1; done > /dev/null 2>&1; "
	    "[ -d /var/db/xbps/keys ]") != 0) {
		tally_skip_note(7, "collect: no xbps here");
		return;
	}
	if (mkdtemp(d) == NULL || setenv("D", d, 1) != 0)
		err(1, "%s", d);
	(void)snprintf(repo, sizeof(repo), "%s/r", d);
	sh("set -e; mkdir -p $D/r/nonfree; cat > $D/mk <<'E'\n"
	    "set -e\n"
	    "# mk <package> <version> <its regulatory.db>: into its repository\n"
	    "p=$D/p.$1; rm -rf $p; mkdir -p $p/usr/lib/firmware\n"
	    "if [ $1 = wireless-regdb ]; then\n"
	    "	echo $3 > $p/usr/lib/firmware/regulatory.db\n"
	    "else echo x > $p/usr/lib/firmware/$1.x; fi\n"
	    "r=$D/r; [ $1 != intel-ucode ] || r=$D/r/nonfree\n"
	    "cd $r; xbps-create -q -A noarch -n $1-$2 -s t $p > /dev/null\n"
	    "xbps-rindex -a $r/$1-$2.noarch.xbps > /dev/null\n"
	    "E\n"
	    "for p in wireless-regdb linux-firmware linux-firmware-intel "
	    "linux-firmware-amd linux-firmware-network sof-firmware "
	    "intel-ucode; do sh $D/mk $p 1_1 one; done");

	tally_check(firmware_collect(repo, NULL, 0, &a, &al) == 0 &&
	    a != NULL && keys_firmware_cpio(a, al, NULL, 0) != 0 &&
	    (f = keys_firmware_find(a, al, KEYS_FIRMWARE_DIR "regulatory.db",
	    &n)) != NULL && n == 4 && memcmp(f, "one\n", 4) == 0 &&
	    keys_firmware_find(a, al, KEYS_FIRMWARE_DIR FIRMWARE_LIST, &n) !=
	    NULL, "collect: the first pick, its file and its list in it");
	/* The index stays and the packages go: a fetch would fail. */
	sh("mkdir $D/away $D/away/nonfree; mv $D/r/*.xbps $D/away; "
	    "mv $D/r/nonfree/*.xbps $D/away/nonfree");
	tally_check(a != NULL && firmware_collect(repo, a, al, &b, &bl) == 0 &&
	    b != NULL && bl == al && memcmp(a, b, al) == 0,
	    "collect: nothing new: the pick the world has, no package read");
	sh("mv $D/away/*.xbps $D/r; mv $D/away/nonfree/*.xbps $D/r/nonfree; "
	    "sh $D/mk wireless-regdb 2_1 two");
	tally_check(a != NULL && firmware_collect(repo, a, al, &c, &cl) == 0 &&
	    c != NULL && (f = keys_firmware_find(c, cl, KEYS_FIRMWARE_DIR
	    "regulatory.db", &n)) != NULL && n == 4 &&
	    memcmp(f, "two\n", 4) == 0 &&
	    firmware_collect(repo, c, cl, &e, &el) == 0 && el == cl,
	    "collect: a new version of one package: fetched, then kept");
	free(e);
	e = NULL;
	/* The microcode's package, any host's: its fetch fails. */
	sh("rm $D/r/nonfree/*.xbps $D/r/linux-firmware-amd-*.xbps");
	tally_check(firmware_collect(repo, NULL, 0, &e, &el) == 0 &&
	    e != NULL && keys_firmware_find(e, el, KEYS_FIRMWARE_DIR
	    "regulatory.db", &n) != NULL && keys_firmware_find(e, el,
	    KEYS_FIRMWARE_DIR FIRMWARE_LIST, &n) == NULL,
	    "collect: a package not fetched: no list, so the next one "
	    "fetches again");
	/* The same again, of a version the world has not. */
	sh("for p in intel-ucode linux-firmware-amd; do sh $D/mk $p 2_1 x; "
	    "done; rm $D/r/nonfree/*.xbps $D/r/linux-firmware-amd-*.xbps");
	tally_check(c != NULL && firmware_collect(repo, c, cl, &g, &gl) == -1 &&
	    g == NULL && gl == 0,
	    "collect: a package not fetched, a world with a pick: refused, "
	    "never a smaller one");
	sh("rm -rf $D/r");
	tally_check(c != NULL && firmware_collect(repo, c, cl, &g, &gl) == -1 &&
	    g == NULL && gl == 0,
	    "collect: no repository, a world with a pick: refused");
	tally_check(firmware_collect(repo, NULL, 0, &g, &gl) == 0 &&
	    g == NULL && gl == 0,
	    "collect: no repository, no pick yet: none, and no failure");
	free(a);
	free(b);
	free(c);
	free(e);
	free(g);
	sh("rm -rf $D");
}

int
main(void)
{
	tally_plan(39);
	test_names();
	test_pkg();
	test_ignored();
	test_family();
	test_sound();
	test_ucode();
	test_list();
	test_collect();
	return (tally_done());
}
