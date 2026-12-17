#!/bin/sh
#
# Copyright (c) 2026 Marco Peereboom <marco@peereboom.us>
#
# Permission to use, copy, modify, and distribute this software for any
# purpose with or without fee is hereby granted, provided that the above
# copyright notice and this permission notice appear in all copies.
#
# THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
# WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
# MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
# ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
# WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
# ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
# OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
#
# test_kernel_patches.sh -- the kernel patches a session's GPU buffers
# in dom0 depend on, those the guests' console on hvc0 depends on,
# the one the monitor's hang blame depends on, and the one that hooks
# NVIDIA's open driver in, are in the tree, each with the line the build
# checks in the patched source, a line the patch itself adds; the blame
# patch's three other lines too; so are the patches to NVIDIA's source,
# kernel/nvidia/patches, as the graft checks them (the Makefile's
# graft), and its pin's form; NVIDIA's SDK headers follow that pin, a
# new tarball at one version too.  The patches are one series, numbered in
# the order they apply, applied to the one pinned source every kernel
# is built from (the host's, guest-std and netvm).  A kernel bump that
# drops one fails here; one that no longer applies fails the build.
# The constant dom0 reads before it offers modifiers on a part with no
# LLC is 1 exactly when the ASYNC patch is here.  The guest kernels have
# no kexec, which the SHUTDOWN patch's kept device relies on.  The source
# a kernel was built from, when there is one, has every checked line.
#
# usage: test_kernel_patches.sh [builddir]

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
export LC_ALL=C
. "$ROOT/regress/tally.sh"
BUILDDIR=${1:-$ROOT/build}
PLAN=56

# The patches, by name: what each keeps dom0's frame from.
PURGE=0001-i915-no-purge-of-a-shared-object.patch
ASYNC=0002-i915-ASYNC-kept-on-a-part-with-no-LLC.patch
# What each keeps a guest whose console is hvc0 from: losing every line
# before the console port is up; a panic spinning on a lock a stopped
# CPU holds; losing "reboot: Power down" to the core's reset; init
# started before the console port is, with no stdin, stdout or stderr.
HVCLIST=0003-virtio_console-the-console-port-listed-before-hvc.patch
PANIC=0004-virtio_console-a-panic-waits-a-bounded-time.patch
SHUTDOWN=0005-virtio_console-the-console-port-kept-at-shutdown.patch
BOOTWAIT=0006-virtio_console-the-console-port-waited-for-at-boot.patch
# What it gives the monitor: every hang named by the live process that
# made the context, or by no one.
BLAME=0007-i915-a-GPU-hang-names-the-live-process.patch
# What it gives a guest with a whole NVIDIA GPU: NVIDIA's open driver,
# grafted at drivers/gpu/nvidia-open by the Makefile, built
# in after drm/.
NVHOOK=0011-gpu-NVIDIA-s-open-driver-built-in-after-drm.patch
# What it gives a guest with a whole GPU: the card alive after a host's
# suspend-to-idle, where D3 kills its firmware.
VFIO_S2IDLE=0013-vfio-pci-a-held-device-stays-in-D0-through-suspend-to-idle.patch
# What it gives the build: zstd at the level the build asks, not kbuild's
# -19 and -22, which cost minutes for a large initramfs.
ZSTD_LEVEL=0014-kbuild-zstd-at-the-level-ZSTD-says.patch
# What it gives the build: a second installer build, its initramfs a list
# with a colon in a name (xbps's keys), not stopped by the first's
# dependency file.
DEP_COLON=0015-kbuild-an-initramfs-list-s-file-names-escaped-in-its-dependencies.patch
# What it gives F8: an Intel NUC11's fan and board temperatures, which its
# BIOS gives the OS no other way.
NUC_EC=0016-hwmon-the-fan-and-temperatures-of-an-Intel-NUC-s-EC.patch
# What it gives F8: the GPU's RAPL zone on a boot whose GPU has not drawn
# when the driver probes.
RAPL_GPU=0017-powercap-the-graphics-plane-kept-before-its-GPU-has-run.patch
# What it keeps dom0's kernel from: an app's nf_tables, ctnetlink and the
# rest of nfnetlink, reached by a user namespace and a net namespace of
# its own.  The cost: netfilter in a user namespace, rootless, is gone.
NFNL_INIT=0018-netfilter-nfnetlink-s-commands-from-the-init-user-namespace-alone.patch
# What it keeps dom0's kernel from: the partition table of a disk it
# was not asked to read, a USB stick's as it arrives.
PART_ASKED=0020-block-a-disk-s-partition-table-read-only-when-root-asks.patch
# What it gives the installer: the files SOF and the HDA amps load named
# by the drivers that claim the device, so firmware.c lays down a sound
# DSP's firmware, topology and the amps' tuning.
SOF_NAMES=0022-ASoC-SOF-and-the-sound-amps-name-the-firmware-they-load.patch
# What it gives the installer: the HDA amps' ACPI ids under their own
# drivers in modules.builtin.modinfo, not lost to serial-multi-instantiate,
# which claims them too.
BUILTIN_ALIAS=0023-modpost-each-builtin-module-keeps-its-own-aliases.patch
# What it gives the installer: an amp's ACPI _SUB, the id it names its
# tuning by when that is not the PCI sound function's.
ACPI_SUB=0024-ACPI-sysfs-a-device-s-_SUB.patch
# What it keeps dom0's kernel from: SOF's probes client, a debug tap on
# the DSP's pipeline, built with every SOF for Intel.
SOF_PROBES=0025-ASoC-SOF-Intel-the-probes-client-with-SOF-debug-alone.patch
NAMED="$PURGE $ASYNC $HVCLIST $PANIC $SHUTDOWN $BOOTWAIT $BLAME $NVHOOK
    $VFIO_S2IDLE $ZSTD_LEVEL $DEP_COLON $NUC_EC $RAPL_GPU $NFNL_INIT
    $PART_ASKED $SOF_NAMES $BUILTIN_ALIAS $ACPI_SUB
    $SOF_PROBES"

# The BLAME patch's other three lines, each file and the line it adds:
# the error state's lookup, the notice ahead of mark_guilty's returns,
# and the notice of a context the GuC reset and i915 ignores.
BLAME_LINES="drivers/gpu/drm/i915/i915_gpu_error.c|	task = pid_task(ctx->pid, PIDTYPE_TGID);
drivers/gpu/drm/i915/gt/intel_reset.c|	i915_gem_context_hang_notice(rq->context);
drivers/gpu/drm/i915/gt/uc/intel_guc_submission.c|		i915_gem_context_hang_notice(ce);"

# A patch's checked line: one, in a file the patch changes, a line the
# patch itself adds.  Prints why not, or nothing.
check_line() {
	_c=$(grep -c '^Check: ' "$1")
	_f=$(sed -n 's/^Check: \([^ ]*\) .*/\1/p' "$1")
	_t=$(sed -n 's/^Check: [^ ]* //p' "$1")
	if [ "$_c" != 1 ] || [ -z "$_t" ]; then
		echo "$_c Check lines, not one"
	elif ! grep -qxF "+++ b/$_f" "$1"; then
		echo "it checks $_f, a file it does not change"
	elif ! grep '^+' "$1" | grep -qF -- "$_t"; then
		echo "it checks a line it does not add: $_t"
	fi
}

for _n in $NAMED; do
	_p="$ROOT/kernel/patches/$_n"
	if [ ! -f "$_p" ]; then
		fail "$_n is not in kernel/patches"
	elif _why=$(check_line "$_p") && [ -n "$_why" ]; then
		fail "$_n: $_why"
	else
		pass "$_n: the build checks a line it adds"
	fi
done

# The BLAME patch adds its other three lines, each in its file.
_n=0
while IFS='|' read -r _f _t; do
	grep -qxF "+++ b/$_f" "$ROOT/kernel/patches/$BLAME" &&
	    grep '^+' "$ROOT/kernel/patches/$BLAME" | grep -qxF -- "+$_t" ||
	    { _n=$((_n + 1)); echo "  $BLAME does not add to $_f: $_t"; }
done <<EOF
$BLAME_LINES
EOF
[ $_n = 0 ] && pass "$BLAME adds its three other lines" ||
    fail "$BLAME lacks $_n of its three other lines"

# Every patch in the tree, named or not, has such a line.
_n=0
for _p in "$ROOT"/kernel/patches/*.patch; do
	[ -f "$_p" ] || continue
	_why=$(check_line "$_p")
	[ -z "$_why" ] || { _n=$((_n + 1)); echo "  $(basename "$_p"): $_why"; }
done
[ $_n = 0 ] && pass "every kernel patch checks a line it adds" ||
    fail "$_n kernel patches do not check a line they add"

# dom0 writes cpu.max for a gfx VM slot and for session_cpu_max: a dom0
# kernel with no CFS_BANDWIDTH has no such file, and the launch fails.
if grep -qx 'CONFIG_CFS_BANDWIDTH=y' "$ROOT/kernel/host.fragment"; then
	pass "dom0's kernel has cpu.max"
else
	fail "kernel/host.fragment has no CFS_BANDWIDTH: no cpu.max in dom0"
fi

# NVIDIA's driver's pin: its version and the sha256 of its source.
if grep -qxE '[0-9]+.[0-9]+.[0-9]+ [0-9a-f]{64}' \
    "$ROOT/kernel/nvidia/upstream"; then
	pass "kernel/nvidia/upstream is a version and a sha256"
else
	fail "kernel/nvidia/upstream is not a version and a sha256"
fi

# Every patch to NVIDIA's source has such a line, as the graft checks.
_n=0
for _p in "$ROOT"/kernel/nvidia/patches/*.patch; do
	[ -f "$_p" ] || { _n=$((_n + 1)); echo "  no NVIDIA patch"; continue; }
	_why=$(check_line "$_p")
	[ -z "$_why" ] || { _n=$((_n + 1)); echo "  $(basename "$_p"): $_why"; }
done
[ $_n = 0 ] && pass "every NVIDIA patch checks a line it adds" ||
    fail "$_n NVIDIA patches do not check a line they add"

# NVIDIA's packages the release carries (the Makefile's NVSTORE), from a
# mirror of our own (file://), so no network is read: each package of
# the pin fetched and held to its sha256, then indexed and the index
# signed by the TEST kernel key; a fetched sum that is not the pin's, a
# cached package that is not, and a mirror without the pkgver each stop
# it, said; a pin of another version stops the make before anything runs.
_w=$(mktemp -d "${TMPDIR:-/tmp}/tkp.XXXXXX")
_v=$(cut -d' ' -f1 "$ROOT/kernel/nvidia/upstream")
_zero=$(head -c 64 /dev/zero | tr '\0' 0)
mkdir -p "$_w/mirror/nonfree" "$_w/p/usr/share/doc"
: > "$_w/pin"
for _p in "nvidia-${_v}_1" "nvidia-libs-${_v}_1"; do
	echo "$_p" > "$_w/p/usr/share/doc/$_p"
	(cd "$_w/p" && xbps-create -A x86_64 -n "$_p" -s test . >/dev/null) &&
	    mv "$_w/p/$_p.x86_64.xbps" "$_w/mirror/nonfree/" &&
	    echo "$_p $(sha256sum < "$_w/mirror/nonfree/$_p.x86_64.xbps" |
	    cut -d' ' -f1)" >> "$_w/pin"
done
_ix="$_w/rel/nvidia/x86_64-repodata"
_dl="$_w/k/dl/nvidia/nvidia-${_v}_1.x86_64.xbps"
store() {
	env -u MAKEFLAGS -u MFLAGS make -s -C "$ROOT" BUILDDIR="$_w/b" \
	    MUSLROOT="$_w/m" KCACHE="$_w/k" RELEASE_OUT="$_w/rel" \
	    RELEASE_KEY=test KPIN="$_w/kpin" MIRROR="file://$_w/mirror" \
	    NVPKGS_PIN="$1" "$_ix.sig" 2>&1
}
store "$_w/pin" > "$_w/out" &&
    [ "$(XBPS_ARCH=x86_64 xbps-query -i --repository="$_w/rel/nvidia" \
    -s nvidia 2>/dev/null | wc -l)" = 2 ] &&
    signify -Vq -p "$ROOT/regress/signify/test-kernel.pub" -m "$_ix" \
    -x "$_ix.sig" &&
    pass "the release's NVIDIA packages: the pin's, indexed, signed" ||
    fail "the release's NVIDIA packages not made: $(tail -n 2 "$_w/out")"
# A cached package not the pin's (the pin moved, the pkgver kept):
# removed at the index, said, and fetched again at the next make.
echo x >> "$_dl"
touch "$_w/pin"
! store "$_w/pin" > "$_w/out" &&
    grep -q "^nvidia: $_dl removed: the next make fetches it again" \
    "$_w/out" && [ ! -e "$_dl" ] && store "$_w/pin" > "$_w/out" &&
    [ -e "$_dl" ] &&
    pass "a cached package not the pin's: removed, said, fetched again" ||
    fail "a cached package not the pin's: $(tail -n 2 "$_w/out")"
sed "1s/ .*/ $_zero/" "$_w/pin" > "$_w/pin.bad"
rm -rf "$_w/k"
! store "$_w/pin.bad" > "$_w/out" &&
    grep -q "^nvidia: nvidia-${_v}_1: sha256 .*, the pin's $_zero" \
    "$_w/out" && [ ! -e "$_dl" ] &&
    pass "a fetched package not the pin's: refused, said, not kept" ||
    fail "a fetched package not the pin's: $(tail -n 2 "$_w/out")"
sed "1s/_1 /_2 /" "$_w/pin" > "$_w/pin.gone"
! store "$_w/pin.gone" > "$_w/out" &&
    grep -q "has no nvidia-${_v}_2: a mirror keeps its newest nvidia" \
    "$_w/out" &&
    pass "a pkgver the mirror has not: refused, said" ||
    fail "a pkgver the mirror has not: $(tail -n 2 "$_w/out")"
printf 'nvidia-0.0.1_1 %s\n' "$_zero" > "$_w/pin.other"
! store "$_w/pin.other" > "$_w/out" &&
    grep -q "nvidia-0.0.1_1 is not NVIDIA $_v" "$_w/out" &&
    pass "a pinned package of another version stops the make" ||
    fail "a pinned package of another version: $(tail -n 2 "$_w/out")"
rm -rf "$_w"

# NVIDIA's SDK headers (the Makefile's NVSDK) follow the pin, its version
# and its sha256: a new tarball at one version is extracted again.  On
# fake tarballs and a pin of their own, its packages' pin at its
# version, in a KCACHE of their own.
_w=$(mktemp -d "${TMPDIR:-/tmp}/tkp.XXXXXX")
_t=open-gpu-kernel-modules-9.9.9
_u=$_t/src/nvidia/arch/nvalloc/unix/include
# sdk_tar text: the tarball, tkp.h in its SDK holding text, and its pin.
sdk_tar() {
	rm -rf "$_w/s"
	mkdir -p "$_w/s/$_t/src/common/sdk/nvidia/inc" "$_w/s/$_u" \
	    "$_w/kc/dl"
	echo "$1" > "$_w/s/$_t/src/common/sdk/nvidia/inc/tkp.h"
	for _h in nv-ioctl.h nv-ioctl-numbers.h nv-ioctl-numa.h nv_escape.h \
	    nv-unix-nvos-params-wrappers.h; do
		: > "$_w/s/$_u/$_h"
	done
	tar -C "$_w/s" -czf "$_w/kc/dl/$_t.tar.gz" "$_t"
	echo "9.9.9 $(sha256sum "$_w/kc/dl/$_t.tar.gz" | cut -d' ' -f1)" \
	    > "$_w/pin"
	printf 'nvidia-9.9.9_1 %s\n' "$_zero" > "$_w/pkgs"
}
sdk_make() {
	env -u MAKEFLAGS -u MFLAGS make -s -C "$ROOT" BUILDDIR="$_w/b" \
	    KCACHE="$_w/kc" NVPIN="$_w/pin" \
	    NVPKGS_PIN="$_w/pkgs" nvsdk > "$_w/log" 2>&1
}
sdk_tar one && sdk_make && grep -qx one "$_w/b/nvsdk-9.9.9/tkp.h" &&
    sdk_tar two && sdk_make && grep -qx two "$_w/b/nvsdk-9.9.9/tkp.h" &&
    pass "a new NVIDIA tarball at one version makes the SDK again" ||
    { cat "$_w/log"; fail "the SDK kept an old tarball at one version"; }
rm -rf "$_w"

# dom0 offers modifiers on a part with no LLC only with the ASYNC patch.
_k=$(sed -n 's/^#define BUS_ASYNC_NO_LLC[[:space:]]*\([01]\)$/\1/p' \
    "$ROOT/bin/swm-wl/wl_session.c")
_w=0; [ -f "$ROOT/kernel/patches/$ASYNC" ] && _w=1
[ "$_k" = "$_w" ] &&
    pass "BUS_ASYNC_NO_LLC is $_k, the ASYNC patch present: $_w" ||
    fail "BUS_ASYNC_NO_LLC is '$_k', the ASYNC patch present: $_w"

# Hang blame's gate reads its forms only on the release the tree pins
# (gpu.h GPU_KERNEL_RELEASE): the pin, the patch and the gate move
# together.  The release is uname's: a pin with no sublevel (7.3) runs
# as its ".0" (7.3.0).
_r=$(sed -n 's/^#define GPU_KERNEL_RELEASE[[:space:]]*"\(.*\)"$/\1/p' \
    "$ROOT/lib/libsession/gpu.h")
_k=$(cut -d' ' -f1 "$ROOT/kernel/upstream")
case $_k in *.*.*) ;; *) _k=$_k.0 ;; esac
[ -n "$_r" ] && [ "$_r" = "$_k" ] &&
    pass "GPU_KERNEL_RELEASE is the pin's release as uname says it, $_k" ||
    fail "GPU_KERNEL_RELEASE is '$_r', the pin's release as uname says it $_k"

# The SHUTDOWN patch leaves a console's device as it is at power-off and
# restart, and resets it only under a kexec, whose next kernel must find
# it reset.  The guest kernels have no kexec at all: guest-std's
# fragment says so, netvm's is merged over it and must not turn it back
# on, and the build checks each .config against them
# (mk/kconfig.mk).  A guest that gains kexec gets the reset
# the patch keeps for it; this says it has none to need.
_g="$ROOT/kernel/guest-std.fragment"
if grep -qx '# CONFIG_KEXEC is not set' "$_g" &&
    grep -qx '# CONFIG_KEXEC_FILE is not set' "$_g" &&
    ! grep -q '^CONFIG_KEXEC' "$ROOT/kernel/netvm.fragment"; then
	pass "the guest kernels, guest-std and netvm, have no kexec"
else
	fail "a guest kernel may have kexec (guest-std or netvm fragment)"
fi

# The source a kernel was built from, when it is this tree's pin and
# patches: every checked line is in it.  The tree is the Makefile's own
# KSRC, read from make, in KCACHE under the digest of its pin (the
# source's, the patches' digests, the patch loop's and the graft's recipe
# text, and on x86_64 NVIDIA's pin and patches), so one there is this
# pin's.
_src=$(make -s -C "$ROOT" BUILDDIR="$BUILDDIR" \
    --eval 'tkp_ksrc: ; @echo "tkp-src $(KSRC)"' tkp_ksrc 2>/dev/null |
    sed -n 's/^tkp-src //p')
_nvver=$(cut -d' ' -f1 "$ROOT/kernel/nvidia/upstream")
if [ -z "$_src" ] || [ ! -f "$_src/Makefile" ]; then
	_why="no source extracted at this pin and these patches: make kernel"
	# One assert a named patch, then BLAME's other lines, the graft's
	# version and its patches: what the else branch asserts.
	skip_note "$_why" $(($(set -- $NAMED; echo $#) + 3))
else
	for _n in $NAMED; do
		_f=$(sed -n 's/^Check: \([^ ]*\) .*/\1/p' "$ROOT/kernel/patches/$_n")
		_t=$(sed -n 's/^Check: [^ ]* //p' "$ROOT/kernel/patches/$_n")
		[ -n "$_t" ] && grep -qF -- "$_t" "$_src/$_f" &&
		    pass "the extracted source carries $_n" ||
		    fail "the extracted source lacks $_n ($_f)"
	done
	_n=0
	while IFS='|' read -r _f _t; do
		grep -qxF -- "$_t" "$_src/$_f" ||
		    { _n=$((_n + 1)); echo "  $_f lacks: $_t"; }
	done <<EOF
$BLAME_LINES
EOF
	[ $_n = 0 ] &&
	    pass "the extracted source carries $BLAME's three other lines" ||
	    fail "the extracted source lacks $_n of $BLAME's other lines"
	# The graft: its version the pin's, and the line each NVIDIA patch
	# checks under kernel-open in the copy at drivers/gpu/nvidia-open.
	_g="$_src/drivers/gpu/nvidia-open"
	[ "$(cat "$_g/VERSION" 2>/dev/null)" = "$_nvver" ] &&
	    pass "the graft is NVIDIA's $_nvver" ||
	    fail "the graft is not NVIDIA's $_nvver ($_g/VERSION)"
	_n=0
	for _p in "$ROOT"/kernel/nvidia/patches/*.patch; do
		_f=$(sed -n 's/^Check: kernel-open\/\([^ ]*\) .*/\1/p' "$_p")
		[ -n "$_f" ] || continue
		_t=$(sed -n 's/^Check: [^ ]* //p' "$_p")
		grep -qF -- "$_t" "$_g/$_f" ||
		    { _n=$((_n + 1)); echo "  $_g/$_f lacks: $_t"; }
	done
	[ $_n = 0 ] && pass "the graft carries each NVIDIA patch's line" ||
	    fail "the graft lacks $_n NVIDIA patches' lines"
fi

# The host kernel built here, when it is: the amps' drivers keep the ACPI
# id serial-multi-instantiate claims too (BUILTIN_ALIAS).
_mi="$BUILDDIR/kernel/obj/host/modules.builtin.modinfo"
if [ -s "$_mi" ]; then
	if tr '\0' '\n' < "$_mi" | grep -qxF \
	    'snd_hda_scodec_cs35l41_i2c.alias=acpi*:CSC3551:*' &&
	    tr '\0' '\n' < "$_mi" | grep -qxF \
	    'serial_multi_instantiate.alias=acpi*:CSC3551:*'; then
		pass "the built host kernel gives CSC3551 to both its drivers"
	else
		fail "the built host kernel's CSC3551 is one driver's alone"
	fi
else
	skip_note "no host kernel built: make kernel-host" 1
fi

tally_done
