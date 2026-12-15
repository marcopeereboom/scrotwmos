/*
 * Copyright (c) 2026 Marco Peereboom <marco@scrotwmos.org>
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

/*
 * Data out of a disposable into its owner, the real keyboard's alone
 * (scrotwmos.conf(5), save_out, copy_out): no message of a session
 * starts one, nor a program's keyboard, nor a button.  A pipe of two
 * jobs (wl_ctl.c, ctl_pipe): the disposable's own, its output the file
 * the user picked of BUS_OPEN_DIR or its CLIPBOARD's text, and the
 * owner's own, its stdin the same, to a name the compositor gives in
 * BUS_OWN_DIR or into its CLIPBOARD.  Recorded, stopped and timed as any
 * job; the bar says it while it runs.
 *
 * save_out first asks the disposable for its files (ctl_own_list), a
 * list panel shows them (panel_save_out), and the one Enter picks goes
 * (out_save): by its inode, which the disposable checks; its name is
 * only shown, never a path.  A list of one shows too: the user sees the
 * name.
 *
 * The key acts on the focused window.  A window that took the focus
 * just before the key -- by mapping, a window closing, the pointer
 * crossing -- is not the one the user looked at: within OUT_SETTLE_MS of
 * the seat's last move, the key is refused.  The same key on a
 * disposable whose pipe runs stops it: on the appliance's dom0, with no
 * control socket, the only stop.
 */

#include "bin/swm-wl/wl.h"
#include "lib/libbus/bus_msg.h"
#include "lib/libsession/session.h"	/* session_now_ms */

#include <err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define OUT_SETTLE_MS	500
#define OUT_LINE_MAX	(BUS_OWN_LIST_MAX / BUS_OWN_LIST_FILES)

/* from's owner, up, and both of a minor that has what: NULL, said. */
static struct bus_session *
out_owner(struct bus_session *from, uint64_t minor, const char *verb)
{
	struct bus_session	*to;
	const char		*owner;

	if ((owner = bus_session_owner(from)) == NULL) {
		warnx("%s: %s is no disposable", verb, bus_session_name(from));
		return (NULL);
	}
	if ((to = bus_session_for_name(owner)) == NULL) {
		warnx("%s: %s's owner %s is not up", verb,
		    bus_session_name(from), owner);
		return (NULL);
	}
	if (bus_session_minor(from) < minor ||
	    bus_session_minor(to) < BUS_MINOR_SPAWN_OWN) {
		warnx("%s: %s or %s takes no job of its own", verb,
		    bus_session_name(from), owner);
		return (NULL);
	}
	return (to);
}

void
out_start(uint64_t what, bool real)
{
	const char		*verb = what == BUS_OWN_FILE_OUT ?
				    "save_out" : "copy_out";
	struct wl_win		*w = wscr.base.focus != NULL ?
				    WL_WIN(wscr.base.focus) : NULL;
	struct bus_session	*from, *to;

	if (!real) {
		warnx("%s: not a device's key, refused", verb);
		return;
	}
	if (w == NULL || !wl_win_is_bus(w) || (from = w->bus_session) ==
	    NULL || bus_session_owner(from) == NULL) {
		warnx("%s: the focused window is no disposable's", verb);
		return;
	}
	if (ctl_pipe_stop(from)) {
		warnx("%s: %s's pipe stopped", verb, bus_session_name(from));
		return;
	}
	if (session_now_ms() - wscr.focus_ms < OUT_SETTLE_MS) {
		warnx("%s: the focus moved as the key came; press it again",
		    verb);
		return;
	}
	if ((to = out_owner(from, what == BUS_OWN_FILE_OUT ?
	    BUS_MINOR_FILE_LIST : BUS_MINOR_SPAWN_OWN, verb)) == NULL)
		return;
	if (what == BUS_OWN_FILE_OUT) {
		if (ctl_own_list(from, verb) != 0) {
			warnx("%s: no job record", verb);
			return;
		}
		warnx("%s: %s's files asked", verb, bus_session_name(from));
		return;
	}
	if (ctl_pipe(from, what, NULL, to, NULL, verb) != 0) {
		warnx("%s: no job record", verb);
		return;
	}
	warnx("%s: %s into %s", verb, bus_session_name(from),
	    bus_session_name(to));
}

/*
 * A line of the list (bus_msg.h FILE_LIST) into f, its name only shown:
 * each byte not printable ASCII a '?', cut at OUT_NAME_MAX - 1.  0, or
 * -1 not a line of one.
 */
static int
out_line(const char *s, struct out_file *f)
{
	unsigned long long	 ino, size;
	long long		 mtime;
	size_t			 i;
	int			 at = -1;

	if (s[0] < '0' || s[0] > '9' || sscanf(s, "%llu %llu %lld %n", &ino,
	    &size, &mtime, &at) != 3 || at < 0 || s[at] == '\0')
		return (-1);
	f->ino = ino;
	f->size = size;
	f->mtime = mtime;
	for (i = 0; s[at + i] != '\0' && i < sizeof(f->name) - 1; i++)
		f->name[i] = s[at + i] >= ' ' && s[at + i] <= '~' ?
		    s[at + i] : '?';
	f->name[i] = '\0';
	return (0);
}

void
out_listed(struct bus_session *bs, const char *list, size_t len)
{
	struct out_file	 f[BUS_OWN_LIST_FILES];
	char		 line[OUT_LINE_MAX];
	const char	*nl;
	size_t		 i = 0, n;
	int		 k = 0;

	while (i < len) {
		if ((nl = memchr(list + i, '\n', len - i)) == NULL ||
		    (n = (size_t)(nl - (list + i))) >= sizeof(line) ||
		    k == BUS_OWN_LIST_FILES)
			break;
		memcpy(line, list + i, n);
		line[n] = '\0';
		if (memchr(line, '\0', n) != NULL ||
		    out_line(line, &f[k]) != 0)
			break;
		k++;
		i += n + 1;
	}
	if (i < len) {
		warnx("save_out: %s's list is not one", bus_session_name(bs));
		return;
	}
	warnx("save_out: %s offers %d file%s", bus_session_name(bs), k,
	    k == 1 ? "" : "s");
	panel_save_out(bus_session_name(bs), f, k);
}

void
out_save(const char *name, const struct out_file *f)
{
	struct bus_session	*from, *to;
	char			 as[BUS_OWN_NAME_MAX];
	char			 stamp[16];
	time_t			 now = time(NULL);
	struct tm		 tm;
	static uint64_t		 n;

	if ((from = bus_session_for_name(name)) == NULL) {
		warnx("save_out: %s is gone", name);
		return;
	}
	if ((to = out_owner(from, BUS_MINOR_FILE_LIST, "save_out")) == NULL)
		return;
	/*
	 * Its session's name, the time and a count of this run's: of
	 * [A-Za-z0-9._-], one a save, never one taken before.
	 */
	if (localtime_r(&now, &tm) == NULL ||
	    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm) == 0)
		stamp[0] = '\0';
	(void)snprintf(as, sizeof(as), "%.32s-%.15s-%llu",
	    bus_session_name(from), stamp, (unsigned long long)++n);
	if (ctl_pipe(from, BUS_OWN_FILE_OUT, f, to, as, "save_out") != 0) {
		warnx("save_out: no job record");
		return;
	}
	warnx("save_out: %s into %s", bus_session_name(from),
	    bus_session_name(to));
}
