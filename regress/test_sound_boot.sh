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
# codec, its sound to a wav file and a 500 Hz tone into its capture,
# both through ALSA's file plugin, at the clock's pace (snd_pace.c).
# Its /init is regress/snd_drive.c: the
# card's master set, the monitor's mixer on it, and a session VM
# launched with its sound socket (-a) and no quiesce or hot-plug slot,
# as a disposable is.
# The guest is guest-std's kernel with regress/l2_snd as its /init: it
# plays three seconds of a 1 kHz tone on its virtio-snd card, records
# two, and powers off.  The legs:
#
#   play: the wav holds the tone, about three seconds of it; the
#      microphone off, the guest records silence;
#   yank: the session yanked before it plays: the guest ends as before,
#      and the wav holds none of it;
#   off:  the mixer with no card: the same;
#   mic:  the microphone on for the session: the guest records the
#      capture's 500 Hz tone, and the wav still holds its own;
#   ct:   a container, not a VM: its program writes the tone into the
#      FIFO the monitor binds in, as PipeWire's sink does: the wav holds
#      it, and 20 ms of it alone, a click, whole.  The microphone on
#      for it, it reads the 500 Hz tone from its
#      microphone's FIFO, as PipeWire's source does;
#   ctuser, vmuser: a real session, a container's and a VM's: this tree's
#      agent on a copy of the test root, told to run a program as the
#      compositor tells it.  The program (snd_session.sh) runs as the
#      session's user and plays by ALSA, by PulseAudio and by PipeWire's
#      own interface, two at once, and by Firefox; it records; it kills
#      PipeWire, which is said, and comes back once.  The wav holds each
#      tone for its time with few gaps, and both at once.
#
# Needs QEMU, nested KVM, cpio, signify, swm-vmm and a test root with
# ALSA's programs and Firefox:
#     make rootfs ROOTFS=<root> ROOTFS_AGENT=build/agent/scrotwmd \
#         ROOTFS_EXTRA='alsa-utils firefox'
# make check-sound builds first what it boots: L1's kernel, the sound
# guest's and the shipped guest's, minutes, and the agent.  Not in
# check-all.
#
# usage: sh regress/test_sound_boot.sh <nested dir> <out dir> <build dir>
#     <root>
#

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/regress/tally.sh"
PLAN=81

[ $# -eq 4 ] || { echo "usage: test_sound_boot.sh <nested dir>" \
    "<out dir> <build dir> <root>" >&2; exit 1; }
NEST=$(cd "$1" && pwd) || { echo "test_sound_boot.sh: no nested dir $1" \
    >&2; exit 1; }
OUT=$2
BUILD=$(cd "$3" && pwd) || { echo "test_sound_boot.sh: no build dir $3" \
    >&2; exit 1; }
SESROOT=$4
VMM=$BUILD/vmm/swm-vmm
AGENT=$BUILD/agent/scrotwmd
NB=$BUILD/regress/nested

echo "=== A session VM's sound, nested (check-sound) ==="

command -v qemu-system-x86_64 > /dev/null 2>&1 || skip "no qemu-system-x86_64"
command -v cpio > /dev/null 2>&1 || skip "no cpio"
command -v signify > /dev/null 2>&1 || skip "no signify"
[ -e /dev/kvm ] || skip "no /dev/kvm"
cat /sys/module/kvm_intel/parameters/nested \
    /sys/module/kvm_amd/parameters/nested 2> /dev/null | grep -q '^[Y1]' ||
    skip "no nested KVM (kvm_intel or kvm_amd nested=N)"
[ -x "$VMM" ] || skip "no $VMM (make vmm)"
[ -x "$AGENT" ] || skip "no $AGENT (make agent)"
# Firefox by its own path: its name in /usr/bin is a link from the root's /.
for _p in bin/aplay lib/firefox/firefox; do
	[ -x "$SESROOT/usr/$_p" ] || skip "no $_p in $SESROOT (make rootfs \
ROOTFS=$SESROOT ROOTFS_AGENT=$AGENT ROOTFS_EXTRA='alsa-utils firefox')"
done
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
KERNEL=$NEST/l1/arch/x86/boot/bzImage
L2KERNEL=$NEST/l2snd/arch/x86/boot/bzImage
SESKERNEL=$(ls "$BUILD"/kernel/Image-guest-std-* 2> /dev/null | head -1)
KVER=$(awk '{ print $1; exit }' "$ROOT/kernel/upstream")

die() {
	echo "FAIL: $*"
	exit 1
}

[ -f "$KERNEL" ] || die "no $KERNEL (make check-sound builds it)"
[ -f "$L2KERNEL" ] || die "no $L2KERNEL"
[ -f "$SESKERNEL" ] || die "no guest-std kernel in $BUILD/kernel"
for _p in snd_drive wavpeak ct_tone snd_tone snd_pace.so; do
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
# blob <kernel>: the guests' kernel in L1's tree, indexed and signed.
K=$OUT/rd/tree/build/kernel
blob() {
	cp "$1" "$K/blob-guest"
	printf 'guest-std %s %s blob-guest\n' "$KVER" \
	    "$(sha256sum "$K/blob-guest" | cut -d' ' -f1)" > "$K/index"
	signify -S -s "$OUT/key/kernel.sec" -m "$K/index" -x "$K/index.sig" ||
	    die "signing the index"
}
blob "$L2KERNEL"
cp "$NB/snd_drive" "$OUT/rd/tree/bin/snd_drive"
cp "$NB/ct_tone" "$OUT/rd/tree/bin/ct_tone"
cp "$VMM" "$OUT/rd/tree/bin/swm-vmm"
mkdir "$OUT/rd/tree/share"
cp "$AGENT" "$NB/wavpeak" "$ROOT/regress/snd_session.sh" "$OUT/rd/tree/bin/"
cp "$ROOT/share/pipewire/swm.conf" "$OUT/rd/tree/share/"
for _hz in 500 1000; do
	"$NB/snd_tone" $_hz 3 > "$OUT/rd/tree/share/t$_hz.raw" ||
	    die "no $_hz Hz tone"
done
rm -f "$OUT/session.img"
make -s --no-print-directory -C "$ROOT" volume ROOTFS="$SESROOT" \
    VOLUME="$OUT/session.img" VOLUME_SIZE=6G || die "no session volume"
ln -sf tree/bin/snd_drive "$OUT/rd/init"
chmod -R go-w "$OUT/rd"

# The card's microphone: a 500 Hz tone, longer than any leg.
"$NB/snd_tone" 500 120 > "$OUT/mic.raw" || die "no microphone tone"

# boot <leg>: L1 with /leg <leg>, its console in <leg>.log, its sound in
# <leg>.wav, the guest's disk a fresh one.  qemu's sound through ALSA's
# file plugin, on a config of the suite's own: out to the wav, in from
# the tone; no sound card of L0's is touched.  More arguments are qemu's.
boot() {
	_l=$1
	shift
	echo "$_l" > "$OUT/rd/leg"
	(cd "$OUT/rd" && find . -mindepth 1 | sed 's|^\./||' |
	    cpio --quiet -o -H newc -R 0:0) > "$OUT/$_l.cpio" ||
	    die "cpio could not write L1's initramfs"
	dd if=/dev/zero of="$OUT/$_l.img" bs=1M count=16 2> /dev/null ||
	    die "no disk"
	rm -f "$OUT/$_l.wav"
	cat > "$OUT/asound.conf" <<-EOF
	pcm.swmout {
		type file
		slave.pcm { type null }
		file "$OUT/$_l.wav"
		format "wav"
	}
	pcm.swmin {
		type file
		slave.pcm { type null }
		file "/dev/null"
		infile "$OUT/mic.raw"
		format "raw"
	}
	EOF
	timeout 600 env ALSA_CONFIG_PATH="$OUT/asound.conf" \
	    LD_PRELOAD="$NB/snd_pace.so" qemu-system-x86_64 \
	    -machine q35 -accel kvm -cpu host \
	    -m 2G -smp 2 -kernel "$KERNEL" -initrd "$OUT/$_l.cpio" \
	    -append "console=ttyS0" \
	    -display none -serial stdio -monitor none -no-reboot -nic none \
	    -drive "file=$OUT/$_l.img,if=virtio,format=raw" \
	    -audiodev "alsa,id=snd0,out.dev=swmout,in.dev=swmin,out.frequency=48000,out.channels=2,out.format=s16,in.frequency=48000,in.channels=2,in.format=s16" \
	    -device ich9-intel-hda,addr=0x1b \
	    -device hda-duplex,audiodev=snd0 "$@" \
	    < /dev/null 2>&1 | tr -d '\r' > "$OUT/$_l.log"
	grep -q '^sndinit: done' "$OUT/$_l.log" ||
	    tail -20 "$OUT/$_l.log" | sed 's/^/    /'
}

# peak <leg> [hz ...]: wavpeak's line for <leg>.wav, or a silent one when
# qemu wrote no frame.
peak() {
	_l=$1
	shift
	"$NB/wavpeak" "$OUT/$_l.wav" "$@" 2> /dev/null ||
	    echo "rate 0 frames 0 peak 0 loud_ms 0 hz 0"
}

# field <line> <name>: the number after <name>.
field() {
	echo "$1" | sed -n "s/.* $2 \([0-9]*\).*/\1/p; s/^$2 \([0-9]*\).*/\1/p" |
	    head -1
}

# least <leg> <line> <name> <n> <what>: at least n in the wav's line; and
# most, at most n.
least() {
	_v=$(field "$2" "$3")
	if [ "${_v:-0}" -ge "$4" ]; then
		pass "$1: $5 ($3 $_v)"
	else
		fail "$1: $5" "$3 ${_v:-none}, not $4"
	fi
}
most() {
	_v=$(field "$2" "$3")
	if [ -n "$_v" ] && [ "$_v" -le "$4" ]; then
		pass "$1: $5 ($3 $_v)"
	else
		fail "$1: $5" "$3 ${_v:-none}, over $4"
	fi
}

for leg in play yank off mic ct; do
	boot $leg
done
# The session legs, their root's volume as made for each, their VM's
# kernel the shipped one, the agent its /init.
blob "$SESKERNEL"
rm -f "$OUT/key/kernel.sec"
for leg in ctuser vmuser; do
	boot $leg -m 4G -smp 4 \
	    -drive "file=$OUT/session.img,if=virtio,format=raw,snapshot=on"
done
rm -f "$OUT/session.img"

for leg in play yank off mic; do
	has "$OUT/$leg.log" "sndinit: sound given" "$leg: the VM's sound given"
	has "$OUT/$leg.log" "l2snd: played" \
	    "$leg: the guest played on the card the VMM made"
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
    [ "$(field "$P" loud_ms)" -ge 2950 ]; then
	pass "play: the wav holds the tone, loud, its three seconds"
else
	fail "play: the wav holds the tone" "$P"
fi
most play "$P" gaps 2 "few gaps in it"
_hz=$(field "$P" hz)
if [ "$_hz" -ge 950 ] && [ "$_hz" -le 1050 ]; then
	pass "play: at 1 kHz"
else
	fail "play: at 1 kHz" "$_hz Hz"
fi

# heard <log> <who>: the hz and loud_ms of what <who> said it heard.
heard() {
	sed -n "s/^.*$2: heard .*\(peak [0-9]* loud_ms [0-9]* hz [0-9]*\)\$/\1/p" \
	    "$1" | head -1
}

H=$(heard "$OUT/play.log" l2snd)
echo "    play heard: $H"
if [ -n "$H" ] && [ "$(field "$H" loud_ms)" -eq 0 ]; then
	pass "play: the microphone off: the guest records silence"
else
	fail "play: the microphone off: the guest records silence" "${H:-none}"
fi

has "$OUT/mic.log" "sndinit: mic 0" "mic: the microphone on for the session"
has "$OUT/mic.log" "monitor: sound: card 0 recording" \
    "mic: the mixer opened the capture"
H=$(heard "$OUT/mic.log" l2snd)
echo "    mic heard: $H"
_hz=$(field "$H" hz)
if [ -n "$H" ] && [ "$(field "$H" loud_ms)" -ge 1500 ] &&
    [ "$_hz" -ge 450 ] && [ "$_hz" -le 550 ]; then
	pass "mic: the guest records the card's 500 Hz"
else
	fail "mic: the guest records the card's 500 Hz" "${H:-none}"
fi
P=$(peak mic)
echo "    mic: $P"
if [ "$(field "$P" loud_ms)" -ge 2950 ]; then
	pass "mic: the wav still holds the guest's tone"
else
	fail "mic: the wav still holds the guest's tone" "$P"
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
    [ "$(field "$P" loud_ms)" -ge 2950 ]; then
	pass "ct: the wav holds the container's tone"
else
	fail "ct: the wav holds the container's tone" "$P"
fi
most ct "$P" gaps 2 "few gaps in it"
least ct "$P" last_ms 19 "a click of 20 ms plays, alone"
most ct "$P" last_ms 22 "and no longer"
has "$OUT/ct.log" "sndinit: mic 0" "ct: the microphone on for the container"
H=$(heard "$OUT/ct.log" cttone)
echo "    ct heard: $H"
_hz=$(field "$H" hz)
if [ -n "$H" ] && [ "$(field "$H" loud_ms)" -ge 1000 ] &&
    [ "$_hz" -ge 450 ] && [ "$_hz" -le 550 ]; then
	pass "ct: the container reads the card's 500 Hz from its FIFO"
else
	fail "ct: the container reads the card's 500 Hz from its FIFO" \
	    "${H:-none}"
fi

# Each tone's file is 3 s: 500 Hz by PulseAudio and by Firefox, 1 kHz by
# ALSA, by PipeWire, and by ALSA again once PipeWire is back.  Firefox's
# is what the user recorded.
for leg in ctuser vmuser; do
	L=$OUT/$leg.log
	has "$L" "sess: uid 500200" "$leg: the program runs as the user"
	for _s in sink alsa pipewire pulse record "sink again" "alsa again" \
	    "none left"; do
		has "$L" "sess: $_s: rc 0" "$leg: $_s"
	done
	P=$(peak $leg 1000 500)
	echo "    $leg: $P"
	least $leg "$P" t1000_ms 8800 "1 kHz by ALSA, PipeWire, ALSA again"
	least $leg "$P" t500_ms 5800 "500 Hz by PulseAudio and by Firefox"
	least $leg "$P" both_ms 2850 "two at once"
	most $leg "$P" gaps 4 "few gaps in five tones"
	for _s in "killed" "killed again"; do
		has "$L" "sess: $_s: rc 0" "$leg: PipeWire ran, $_s"
	done
	H=$(sed -n 's/^.*sess: heard: //p' "$L" | head -1)
	echo "    $leg heard: $H"
	least $leg "${H:-none}" loud_ms 2900 "the user records the card's tone"
	has "$L" "sound: /usr/bin/pipewire ended: no sound" \
	    "$leg: PipeWire's death said"
	has "$L" "sound: ended as it started: no sound" \
	    "$leg: its second death said, and not started again"
	has "$L" "sndinit: guest ended exit 0" "$leg: the session stopped"
	has "$L" "sndinit: done" "$leg: L1 to its end"
done

tally_done
