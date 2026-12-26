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
# mk/void-pkgs.mk -- the build and test host's packages on Void Linux,
# the one list: Makefile.void installs them, and the Makefile's
# check-env asks for each suite's.

# make, make test.
VOID_TREE = git base-devel pkgconf clang mdocml libxkbcommon-devel \
	libseat-devel libinput-devel pixman-devel wayland-devel libdrm-devel \
	wlroots0.20-devel libwebsockets-devel libzstd-devel libyaml-devel \
	Vulkan-Headers iproute2 curl tar bzip2 zstd cpio signify \
	e2fsprogs qemu-img
# swm-x11.
VOID_X11 = libxcb-devel libX11-devel xcb-util-wm-devel \
	xcb-util-keysyms-devel xcb-util-devel libXft-devel libXt-devel \
	libXcursor-devel fontconfig-devel freetype-devel
# make media: the kernels, the roots, the disks.
VOID_MEDIA = sudo meson ninja bison flex bc perl openssl-devel \
	elfutils-devel wayland-protocols python3 xz binutils glibc-devel \
	libffi-devel expat-devel cryptsetup xfsprogs dosfstools util-linux \
	bash
# The proofs (qemu, its firmware, a TPM) and the test legs: cdrtools
# has the mkisofs that makes the netplace seed.
VOID_PROOFS = qemu qemu-firmware ImageMagick swtpm cdrtools
VOID_LEGS = wlrctl wtype grim xorg-server-xwayland xorg-server-xvfb \
	xdotool xterm xdpyinfo strace foot gvim
# swm-console, which "all" does not make, and its suite.
VOID_CONSOLE = libjpeg-turbo-devel openh264-devel wlr-randr openssh
# The root suites: the time travel's btrfs, the network isolation's
# nft, arping and ping, a user's id maps.
VOID_ROOT = btrfs-progs nftables iputils shadow
