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

/*
 * zone.h -- the time zones, with no zone file: a dom0 has none.
 *
 * The table (zone_tab.h, made from tzdata by make -C lib/libcompat
 * zone-tab) has the names of zone.tab and UTC, and never loses one, each
 * with its POSIX TZ rule, the zone's rule of now.  A time from before a
 * zone changed its rule is told by the rule of now.
 */

#ifndef _LIBCOMPAT_ZONE_H_
#define _LIBCOMPAT_ZONE_H_

#include <stddef.h>
#include <time.h>

#define ZONE_NAME_LEN	32	/* a name's field, its NULs in */
#define ZONE_ABBREV_LEN	8	/* "+1345", "AKST" and a NUL */

/* The tzdata release the table is of: "2026f". */
const char	*zone_release(void);
/* The table's names in order: the i'th, NULL past the last. */
const char	*zone_name(size_t i);
/* The table's own name, kept for good; NULL for one not in it. */
const char	*zone_find(const char *name);
/* name's POSIX TZ rule; NULL for a name not in the table. */
const char	*zone_rule(const char *name);
/*
 * Whether a field of ZONE_NAME_LEN bytes holds a zone: all NULs, none
 * set, or a name of the table and then NULs alone.
 */
int		 zone_ok(const char *field);
/*
 * The names typed is part of, case aside, a space as an underscore, into
 * out, max at most, the one it is whole first.  How many there are; 0
 * for "".
 */
size_t		 zone_match(const char *typed, const char **out, size_t max);
/*
 * t in rule into tm, and its abbreviation: 0, or -1 for a rule that does
 * not read or a t past what a tm holds.
 */
int		 zone_time(const char *rule, time_t t, struct tm *tm,
		    char abbrev[ZONE_ABBREV_LEN]);
/*
 * The zone this program tells time in: a name of the table, or "", libc's
 * own, as before the first call.  0, or -1 for a name not in the table,
 * the zone as it was.
 */
int		 zone_set(const char *name);
/* strftime(3) of t in that zone; 0 also for a t it cannot tell. */
size_t		 zone_strftime(char *buf, size_t len, const char *fmt,
		    time_t t);

#endif /* _LIBCOMPAT_ZONE_H_ */
