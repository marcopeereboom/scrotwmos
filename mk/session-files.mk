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

#
# mk/session-files.mk -- a session's files beside its agent, in every
# root that has one: the scrotwmd package's (mk/world-repo.mk) and make
# rootfs's (mk/rootfs.mk).
#
#   usr/share/pipewire/swm.conf  the PipeWire scrotwmd starts
#                                (bin/scrotwmd/sound.c)
#   etc/alsa/conf.d              ALSA's default device PipeWire's, by the
#                                files alsa-pipewire ships, which ALSA
#                                reads only from there
#
SESSION_FILES_TOP := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))..)
SESSION_FILES = $(SESSION_FILES_TOP)/share/pipewire/swm.conf
# $(call session_files,<root>,<sudo, or none>)
define session_files
$(2) install -D -m 0644 $(SESSION_FILES) $(1)/usr/share/pipewire/swm.conf
$(2) install -d -m 0755 $(1)/etc/alsa/conf.d
for f in 50-pipewire 99-pipewire-default; do $(2) ln -sfn \
    /usr/share/alsa/alsa.conf.d/$$f.conf $(1)/etc/alsa/conf.d/$$f.conf || \
    exit 1; done
endef
