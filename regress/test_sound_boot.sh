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
# test_sound_boot.sh -- a session VM's sound in nested QEMU (make
# check-sound).  L1 is QEMU q35 with our host kernel's config and the
# onboard sound a desktop has: an ICH9 HD Audio at 00:1b.0 with a duplex
# codec, its sound to a wav file.  Its /init is regress/snd_drive.c: the
# card's master set, the monitor's mixer on it, and a session VM
# launched as the monitor launches one, its sound given on its slot.
# The guest is guest-std's kernel with regress/l2_snd as its /init: it
# plays three seconds of a 1 kHz tone on its virtio-snd card and powers
# off.  The legs:
#
#   play: the wav holds the tone, about three seconds of it;
#   yank: the session yanked before it plays: the guest ends as before,
#      and the wav holds none of it;
#   off:  the mixer with no card: the same;
#   ct:   a container, not a VM: its program writes the tone into the
#      FIFO the monitor binds in, as PipeWire's sink does: the wav holds
#      it.
#
# Needs QEMU, nested KVM, cpio, signify and swm-vmm.  make check-sound
# builds first what it boots: L1's kernel and the sound guest's, two
# kernels, minutes.  Not in check-all.
#
# usage: sh regress/test_sound_boot.sh <nested dir> <out dir> <build dir>
#

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/regress/tally.sh"
PLAN=25

[ $# -eq 3 ] || { echo "usage: test_sound_boot.sh <nested dir>" \
    "<out dir> <build dir>" >&2; exit 1; }
NEST=$(cd "$1" && pwd) || { echo "test_sound_boot.sh: no nested dir $1" \
    >&2; exit 1; }
OUT=$2
BUILD=$(cd "$3" && pwd) || { echo "test_sound_boot.sh: no build dir $3" \
    >&2; exit 1; }
VMM=$BUILD/vmm/swm-vmm
NB=$BUILD/regress/nested

echo "=== A session VM's sound, nested (check-sound) ==="

command -v qemu-system-x86_64 > /dev/null 2>&1 || skip "no qemu-system-x86_64"
command -v cpio > /dev/null 2>&1 || skip "no cpio"
command -v signify > /dev/null 2>&1 || skip "no signify"
[ -e /dev/kvm ] || skip "no /dev/kvm"
[ "$(cat /sys/module/kvm_intel/parameters/nested 2>/dev/null)" = Y ] ||
    skip "no nested KVM (kvm_intel nested=Y)"
[ -x "$VMM" ] || skip "no $VMM (make vmm)"
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
KERNEL=$NEST/l1/arch/x86/boot/bzImage
L2KERNEL=$NEST/l2snd/arch/x86/boot/bzImage
KVER=$(awk '{ print $1; exit }' "$ROOT/kernel/upstream")

die() {
	echo "FAIL: $*"
	exit 1
}

[ -f "$KERNEL" ] || die "no $KERNEL (make check-sound builds it)"
[ -f "$L2KERNEL" ] || die "no $L2KERNEL"
for _p in snd_drive wavpeak ct_tone; do
	[ -x "$NB/$_p" ] || die "no $NB/$_p (make -C regress nested-sound)"
done

# L1's tree: the marker, the suite's key, the guest's kernel indexed and
# signed, the VMM, and snd_drive as /init.
rm -rf "$OUT/rd" "$OUT/key"
mkdir -p "$OUT/rd/tree/kernel/keys" "$OUT/rd/tree/build/kernel" \
    "$OUT/rd/tree/bin" "$OUT/key"
signify -G -n -p "$OUT/key/kernel.pub" -s "$OUT/key/kernel.sec" ||
    die "signify could not make the suite's key"
cp "$ROOT/kernel/TREE" "$OUT/rd/tree/kernel/"
cp "$OUT/key/kernel.pub" "$OUT/rd/tree/kernel/keys/kernel.pub"
K=$OUT/rd/tree/build/kernel
cp "$L2KERNEL" "$K/blob-guest"
printf 'guest-std %s %s blob-guest\n' "$KVER" \
    "$(sha256sum "$K/blob-guest" | cut -d' ' -f1)" > "$K/index"
signify -S -s "$OUT/key/kernel.sec" -m "$K/index" -x "$K/index.sig" ||
    die "signing the index"
rm -f "$OUT/key/kernel.sec"
cp "$NB/snd_drive" "$OUT/rd/tree/bin/snd_drive"
cp "$NB/ct_tone" "$OUT/rd/tree/bin/ct_tone"
cp "$VMM" "$OUT/rd/tree/bin/swm-vmm"
ln -sf tree/bin/snd_drive "$OUT/rd/init"
chmod -R go-w "$OUT/rd"

# boot <leg>: L1 with /leg <leg>, its console in <leg>.log, its sound in
# <leg>.wav, the guest's disk a fresh one.
boot() {
	echo "$1" > "$OUT/rd/leg"
	(cd "$OUT/rd" && find . -mindepth 1 | sed 's|^\./||' |
	    cpio --quiet -o -H newc -R 0:0) > "$OUT/$1.cpio" ||
	    die "cpio could not write L1's initramfs"
	dd if=/dev/zero of="$OUT/$1.img" bs=1M count=16 2> /dev/null ||
	    die "no disk"
	rm -f "$OUT/$1.wav"
	timeout 600 qemu-system-x86_64 -machine q35 -accel kvm -cpu host \
	    -m 2G -smp 2 -kernel "$KERNEL" -initrd "$OUT/$1.cpio" \
	    -append "console=ttyS0" \
	    -display none -serial stdio -monitor none -no-reboot -nic none \
	    -drive "file=$OUT/$1.img,if=virtio,format=raw" \
	    -audiodev "wav,id=snd0,path=$OUT/$1.wav,out.frequency=48000,out.channels=2,out.format=s16" \
	    -device ich9-intel-hda,addr=0x1b \
	    -device hda-duplex,audiodev=snd0 \
	    < /dev/null 2>&1 | tr -d '\r' > "$OUT/$1.log"
	grep -q '^sndinit: done' "$OUT/$1.log" ||
	    tail -20 "$OUT/$1.log" | sed 's/^/    /'
}

# peak <leg>: wavpeak's line for <leg>.wav, or a silent one when qemu
# wrote no frame.
peak() {
	"$NB/wavpeak" "$OUT/$1.wav" 2> /dev/null ||
	    echo "rate 0 frames 0 peak 0 loud_ms 0 hz 0"
}

# field <line> <name>: the number after <name>.
field() {
	echo "$1" | sed -n "s/.* $2 \([0-9]*\).*/\1/p; s/^$2 \([0-9]*\).*/\1/p" |
	    head -1
}

for leg in play yank off ct; do
	boot $leg
done

for leg in play yank off; do
	has "$OUT/$leg.log" "sndinit: sound given" "$leg: the VM's sound given"
	has "$OUT/$leg.log" "virtio-snd: the monitor's socket taken" \
	    "$leg: the VMM took its sound socket"
	has "$OUT/$leg.log" "sndinit: guest ended exit 0" \
	    "$leg: the guest played and powered off"
	has "$OUT/$leg.log" "sndinit: done" "$leg: L1 to its end"
	_s=$(sed -n 's/^sndinit: guest ended exit 0 in \([0-9]*\) s$/\1/p' \
	    "$OUT/$leg.log")
	if [ -n "$_s" ] && [ "$_s" -le 20 ]; then
		pass "$leg: the guest's tone at the card's pace (${_s} s)"
	else
		fail "$leg: the guest's tone at the card's pace" "${_s:-none} s"
	fi
done

P=$(peak play)
echo "    play: $P"
has "$OUT/play.log" "monitor: sound: card 0 playing" \
    "play: the mixer opened the card"
if [ "$(field "$P" peak)" -gt 4000 ] &&
    [ "$(field "$P" loud_ms)" -ge 2500 ]; then
	pass "play: the wav holds the tone, loud, about three seconds"
else
	fail "play: the wav holds the tone" "$P"
fi
_hz=$(field "$P" hz)
if [ "$_hz" -ge 950 ] && [ "$_hz" -le 1050 ]; then
	pass "play: at 1 kHz"
else
	fail "play: at 1 kHz" "$_hz Hz"
fi

has "$OUT/yank.log" "sndinit: yanked 0" "yank: the session yanked"
for leg in yank off; do
	P=$(peak $leg)
	echo "    $leg: $P"
	if [ "$(field "$P" loud_ms)" -eq 0 ]; then
		pass "$leg: the wav holds none of the tone"
	else
		fail "$leg: the wav holds none of the tone" "$P"
	fi
done

has "$OUT/ct.log" "sndinit: sound given" "ct: the container's FIFO made"
has "$OUT/ct.log" "cttone: wrote 144000 frames" \
    "ct: the container wrote its tone into its FIFO"
has "$OUT/ct.log" "sndinit: guest ended exit 0" "ct: the container ended"
P=$(peak ct)
echo "    ct: $P"
if [ "$(field "$P" peak)" -gt 4000 ] &&
    [ "$(field "$P" loud_ms)" -ge 2500 ]; then
	pass "ct: the wav holds the container's tone"
else
	fail "ct: the wav holds the container's tone" "$P"
fi

tally_done
