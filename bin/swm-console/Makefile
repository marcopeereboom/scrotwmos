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

include ../../mk/cc.mk
CFLAGS +=	$(TREE_CFLAGS) -D_GNU_SOURCE -I$(B)
LDADD +=	-lwebsockets -lwayland-client -lxkbcommon -lturbojpeg -lopenh264 -lz

PROG =		swm-console
SRCS =		main.c connect.c desk.c link.c outputs.c proto.c remote.c
PROTO =		wlr-screencopy-unstable-v1 virtual-keyboard-unstable-v1 \
		wlr-virtual-pointer-unstable-v1 \
		wlr-output-management-unstable-v1 \
		wlr-data-control-unstable-v1 swm-remote-v1
include ../../mk/bsd.prog.mk

vpath %.xml	../../regress ../swm-wl
$(B)/%-client.h: %.xml | $(B)
	wayland-scanner client-header $< $@.tmp && mv $@.tmp $@
$(B)/%-code.c: %.xml | $(B)
	wayland-scanner private-code $< $@.tmp && mv $@.tmp $@
$(B)/main.o $(B)/desk.o $(B)/outputs.o $(B)/remote.o: $(PROTO:%=$(B)/%-client.h)
$(B)/proto.o: $(PROTO:%=$(B)/%-code.c)
all: $(B)/www/console.html
$(B)/www/console.html: www/console.html | $(B)
	mkdir -p $(B)/www
	cp $< $@.tmp && mv $@.tmp $@
