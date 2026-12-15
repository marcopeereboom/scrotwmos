#!/bin/sh
#
# Copyright (c) 2026 Marco Peereboom <marco@scrotwmos.org>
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

#
# read-byol.sh -- run a command over an installed byol's root, read-only.
# The image's LUKS root opened by the stub's password, its store opened
# with the ESP's help, the root image mounted read-only at <root> (its
# log replayed at the mount), the store at <root>.store; the command run
# there, its exit the script's.  Everything closed at exit.  The install
# proof's byol stage and test_travel's byol disposable leg read with it.
#
# usage: SWM_WPASS=<password> sh read-byol.sh <image> <root> <command> [arg]...
#   As root.  The password is in the environment, never on argv.
#   env: SWMTOOL  the swmtool that opens the store (default
#        <repo>/build/installer/swmtool)
set -u

IMG=${1:?image}; R=${2:?root}; shift 2
[ $# -gt 0 ] || { echo "read-byol: no command" >&2; exit 2; }
REPO=$(cd "$(dirname "$0")/../.." && pwd)
ST=${SWMTOOL:-$REPO/build/installer/swmtool}
MAP="swm-byol-$$"

[ "$(id -u)" -eq 0 ] || { echo "read-byol: run as root" >&2; exit 2; }
[ -n "${SWM_WPASS:-}" ] || { echo "read-byol: SWM_WPASS not set" >&2; exit 2; }

LOOP=$(losetup -fP --show "$IMG") || exit 1
trap 'umount "$R" 2> /dev/null; umount "$R.esp" 2> /dev/null;
    "$ST" store close "$MAP" "$R.store" 2> /dev/null;
    cryptsetup close "$MAP" 2> /dev/null; losetup -d "$LOOP"' EXIT
udevadm settle
DEV=$(blkid -o device -t TYPE=crypto_LUKS "$LOOP"p*) ||
    { echo "read-byol: no LUKS root on $IMG" >&2; exit 1; }
printf %s "$SWM_WPASS" | cryptsetup open --key-file - "$DEV" "$MAP" ||
    exit 1
mkdir -p "$R" "$R.esp" "$R.store"
mount -o ro "${LOOP}p1" "$R.esp" || exit 1
printf '%s\n' "$SWM_WPASS" | "$ST" store open "/dev/mapper/$MAP" "$MAP" \
    "$R.store" "esp:$R.esp" || exit 1
umount "$R.esp"
mount -o ro "$("$ST" store dev "/dev/mapper/$MAP" "$MAP")" "$R" || exit 1
"$@"
