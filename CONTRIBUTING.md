# Contributing to scrotwmos

Short version: write the code as if it belongs in OpenBSD.

## Code

- Write C in OpenBSD KNF, as style(9) describes it.  The tree builds
  with `-Wall -Wextra -Werror` and more flags (`STRICT` in
  [mk/cc.mk](mk/cc.mk)).  A warning breaks the build.
- Fix the root cause in the code that is wrong.  First, trace the full
  call path.  The fix is almost always a small change to existing code.
- Before you add a new global, struct, or code path, find out if the
  existing code already does it.
- Do not reimplement what wlroots, XCB, or another linked library
  already does.  Read the library's headers before you write rendering,
  compositing, input, or protocol code.
- Do not duplicate code.  Write code that reads like a book.  Add a
  comment only when it says something that the code does not say.
- The tree is C and POSIX sh, plus the page that `swm-web` serves to
  the browser.  Ask before you add a new language, interpreter, or
  dependency.  This rule applies to tests too.
- Use American spelling in code and in docs.

## Security

- Wipe a secret at its last use.
- Never put a secret in argv, the environment, a log, or the output of a
  dry run.
- Do not use fail-open defaults.  Remove the default.  Make the code
  fail closed.
- Make a test mode complain at compile time and at boot.

## The build

The build is a set of make rules.

- Do not let a script do build work that make cannot see.
- Make every input a prerequisite.
- Make the build correct under `-j`, with no `.NOTPARALLEL`.  The suites
  of a run run at once.
- Make sure that a rerun after a failure continues from the failed step.
- Make sure that one change rebuilds only what depends on it.

Some test steps still run from the scripts in `scripts/appliance/`.
Do not add to these scripts.

## Tests

`make test` runs the unit tests.  `make check-all` runs every suite the
box can run.  A test failure is a bug until you prove that it is not.
Do not skip a test that fails.

### A test box

The suites that boot VMs or run as root need a test box.  Each such
suite first runs its own check, `make check-env-<suite>`, and
`check-all` first runs `make check-env`, the needs of all its suites.
A check names each thing the box lacks in one list, and stops.  Each
suite's needs are data in the Makefile (`<suite>.box`, `.pkgs`,
`.build`, `.tmp`).  A suite may need:

- the test root, `ROOTFS` (`~/scrotwmos-root`), the root of the guests
  and the containers;
- no directory from `/` to the tree or to `BUILDDIR`, its links
  resolved, that a group or other may write, unless it is sticky.  The
  session launcher trusts no such tree, and its tests skip.  A checkout
  made under umask 002 makes one: use umask 022, or `chmod go-w`;
- `/dev/kvm` to open, `sudo -n`, and OVMF's code and vars files;
- its packages, from the one list in `mk/void-pkgs.mk`, which
  `make -f Makefile.void deps` installs.  A package also counts as there
  when a command it provides is on the box;
- the room it writes: the install proof, `DISK_GB` for its base disk
  and for each leg's copy, less what those disks hold now; a VM suite,
  `VM_VOLUME_GB` for each of the `VM_VOLUMES` volumes it makes at once
  in `/tmp` (`mk/testbox.mk`).

## Man pages

Write man pages in mdoc.  `make lint-man` lints them with
`mandoc -Tlint -W warning`, and `make test` runs this lint too.  Add each
new man page to the `MANPAGES` list in the top-level
[Makefile](Makefile).

## License

The license is ISC.  Put this header in each new file, in the comment
syntax of that file:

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

Code from spectrwm keeps its full 11-author block (see
[LICENSE](LICENSE)).  Vendored code keeps its own headers without
change.  Keep each `VENDOR/CREDITS` file in step with
the code vendored beside it.
