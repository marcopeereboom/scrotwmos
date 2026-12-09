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
# mk/testbox.mk -- what the VM tests make, read by the Makefile's
# check-env and by regress/Makefile, which gives it to the scripts.
#
# VM_VOLUME_GB: the size of each volume a VM test makes (make_volume),
# in TMPDIR.  VM_VOLUMES: how many test_vm_session makes at once, the
# most of any suite.
VM_VOLUME_GB = 4
VM_VOLUMES = 3
