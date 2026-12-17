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
# mk/proof-slots.awk -- the proof's slot count from /proc/meminfo, in
# MiB, as the Makefile's PROOF_SLOTS takes it (its block says the rule):
# the count, or "lack:" and why no slot runs.  From the environment: u,
# the PROOF_SLOTS given (none: count); m, q and h, PROOF_MACHINE_MIB,
# PROOF_QEMU_MIB and PROOF_BOX_MIB; c, the box's CPUs, and s, a
# machine's (PROOF_SMP): no more slots than the CPUs run machines, as a
# guest starved of CPU stops past its steps' waits.

function whole(v) {
	return (v ~ /^[1-9][0-9]*$/)
}

BEGIN {
	u = ENVIRON["u"]
	m = ENVIRON["m"]
	q = ENVIRON["q"]
	h = ENVIRON["h"]
	c = ENVIRON["c"]
	s = ENVIRON["s"]
}

/^MemTotal:/ { t = int($2 / 1024) }
/^MemAvailable:/ { a = int($2 / 1024) }

END {
	if (!whole(m) || !whole(q) || !whole(h))
		print "lack: PROOF_MACHINE_MIB, PROOF_QEMU_MIB and" \
		    " PROOF_BOX_MIB: whole numbers of MiB"
	else if (!whole(c) || !whole(s))
		print "lack: PROOF_SMP and the box's CPUs (getconf" \
		    " _NPROCESSORS_ONLN): whole numbers"
	else if (a == "" || t == "")
		print "lack: no MemTotal or MemAvailable in /proc/meminfo" \
		    " to count the proof slots by"
	else if (t < m + q + h)
		print "lack: " m + q + h " MiB of memory for one proof" \
		    " slot: the box has " t " MiB"
	else if (u != "")
		print (whole(u) ? u : "lack: PROOF_SLOTS: not a whole" \
		    " number of 1 or more")
	else {
		k = int((a - h) / (m + q))
		if (k > int(c / s))
			k = int(c / s)
		print (k < 1 ? 1 : k)
	}
}
