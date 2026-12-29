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
 * test_zone -- the zones' table and the time told by it
 * (lib/libcompat/zone.c): each rule against libc's own reading of it as
 * a TZ, every half hour of some years, and the table against this host's
 * tzdata when that is of the table's release.
 */

#include "lib/libcompat/zone.h"
#include "tally.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ZONEINFO	"/usr/share/zoneinfo"

/* t in the zone name, "YYYY-mm-dd HH:MM:SS abbreviation dst offset". */
static const char *
told(const char *name, time_t t)
{
	static char	s[96];
	char		day[32], abbrev[ZONE_ABBREV_LEN];
	struct tm	tm;

	if (zone_rule(name) == NULL ||
	    zone_time(zone_rule(name), t, &tm, abbrev) != 0)
		return ("-");
	(void)strftime(day, sizeof(day), "%Y-%m-%d %H:%M:%S", &tm);
	(void)snprintf(s, sizeof(s), "%s %s %d %ld", day, abbrev, tm.tm_isdst,
	    tm.tm_gmtoff);
	return (s);
}

static void
test_told(void)
{
	static const struct {
		const char	*name;
		time_t		 t;
		const char	*want;
	} c[] = {
		/* North: 2027-03-14 08:00 UTC, 2027-11-07 07:00 UTC. */
		{ "America/Chicago", 1805011199,
		    "2027-03-14 01:59:59 CST 0 -21600" },
		{ "America/Chicago", 1805011200,
		    "2027-03-14 03:00:00 CDT 1 -18000" },
		{ "America/Chicago", 1825570799,
		    "2027-11-07 01:59:59 CDT 1 -18000" },
		{ "America/Chicago", 1825570800,
		    "2027-11-07 01:00:00 CST 0 -21600" },
		/* South, over the new year: 2027-01-01 00:00 UTC. */
		{ "Australia/Sydney", 1798761600,
		    "2027-01-01 11:00:00 AEDT 1 39600" },
		{ "Australia/Sydney", 1814400000,
		    "2027-07-01 10:00:00 AEST 0 36000" },
		{ "Australia/Adelaide", 1798761600,
		    "2027-01-01 10:30:00 ACDT 1 37800" },
		/* Winter is the change: Dublin's IST is its standard time. */
		{ "Europe/Dublin", 1798761600,
		    "2027-01-01 00:00:00 GMT 1 0" },
		{ "Europe/Dublin", 1814400000,
		    "2027-07-01 01:00:00 IST 0 3600" },
		/* No change, and offsets that are no whole hour. */
		{ "Asia/Kolkata", 1798761600,
		    "2027-01-01 05:30:00 IST 0 19800" },
		{ "Asia/Kathmandu", 1798761600,
		    "2027-01-01 05:45:00 +0545 0 20700" },
		{ "Pacific/Marquesas", 1798761600,
		    "2026-12-31 14:30:00 -0930 0 -34200" },
		{ "America/Phoenix", 1814400000,
		    "2027-06-30 17:00:00 MST 0 -25200" },
		{ "UTC", 0, "1970-01-01 00:00:00 UTC 0 0" },
		{ "America/New_York", 0, "1969-12-31 19:00:00 EST 0 -18000" },
	};
	const char	*got;
	size_t		 i;

	for (i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
		got = told(c[i].name, c[i].t);
		if (!tally_check(strcmp(got, c[i].want) == 0, "%s at %lld: %s",
		    c[i].name, (long long)c[i].t, c[i].want))
			tally_detail("told %s", got);
	}
}

/* Rule as libc reads it, from from for n half hours: the first apart. */
static int
same_as_libc(const char *rule, time_t from, int n)
{
	struct tm	a, b;
	char		abbrev[ZONE_ABBREV_LEN];
	time_t		t;
	int		i;

	(void)setenv("TZ", rule, 1);
	tzset();
	for (i = 0, t = from; i < n; i++, t += 1800) {
		if (localtime_r(&t, &a) == NULL ||
		    zone_time(rule, t, &b, abbrev) != 0 ||
		    a.tm_year != b.tm_year || a.tm_yday != b.tm_yday ||
		    a.tm_mon != b.tm_mon || a.tm_mday != b.tm_mday ||
		    a.tm_wday != b.tm_wday || a.tm_hour != b.tm_hour ||
		    a.tm_min != b.tm_min || a.tm_sec != b.tm_sec ||
		    a.tm_isdst != b.tm_isdst || a.tm_gmtoff != b.tm_gmtoff ||
		    strcmp(a.tm_zone, abbrev) != 0) {
			tally_detail("%s at %lld: libc %02d:%02d %s", rule,
			    (long long)t, a.tm_hour, a.tm_min, a.tm_zone);
			return (0);
		}
	}
	return (1);
}

static void
test_rules(void)
{
	const char	*rule, *name;
	size_t		 i, k;
	int		 ok = 1, far = 1;

	for (i = 0; (name = zone_name(i)) != NULL; i++) {
		rule = zone_rule(name);
		for (k = 0; k < i && strcmp(zone_rule(zone_name(k)), rule) != 0;
		    k++)
			;
		if (k < i)
			continue;	/* seen */
		/* 2026-12-01 for two years; 2099-12-01 and 2100, no leap. */
		ok = same_as_libc(rule, 1796083200, 2 * 366 * 48) && ok;
		far = same_as_libc(rule, 4099766400, 400 * 48) && far;
	}
	(void)unsetenv("TZ");
	tzset();
	tally_check(ok && i > 400, "each rule of the table as libc reads it, "
	    "each half hour of two years with a leap day");
	tally_check(far, "and of 2100, no leap year");
}

static void
test_bad(void)
{
	static const char	*bad[] = { "", "UTC", "3", "<+03-3", "<>3",
				    "CET-1CEST", "CET-1CEST,M3.5.0",
				    "CET-1CEST,M3.5.0,M10.5.0/", "CET-1x",
				    "CET-1CEST,M13.5.0,M10.5.0",
				    "CET-1CEST,M3.6.0,M10.5.0",
				    "CET-1CEST,M3.5.7,M10.5.0",
				    "CET-1CEST,J60,J300", "ABCDEFGH1",
				    "CET-1CEST,M3.5.0,M10.5.0/3x",
				    "CET-1000", "CET-1:" };
	struct tm		 tm;
	char			 abbrev[ZONE_ABBREV_LEN];
	size_t			 i;
	int			 ok = 1;

	for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		if (zone_time(bad[i], 0, &tm, abbrev) == 0) {
			tally_detail("read: \"%s\"", bad[i]);
			ok = 0;
		}
	tally_check(ok, "a rule that does not read tells no time");
}

static void
test_names(void)
{
	char		 f[ZONE_NAME_LEN];
	const char	*m[3], *name;
	size_t		 i, n;
	int		 ok = 1;

	for (i = 0; (name = zone_name(i)) != NULL; i++) {
		memset(f, 0, sizeof(f));
		if (strlen(name) >= sizeof(f) || (i > 0 &&
		    strcmp(zone_name(i - 1), name) >= 0) ||
		    zone_rule(name) == NULL)
			ok = 0;
		else {
			memcpy(f, name, strlen(name));
			ok = ok && zone_ok(f);
		}
	}
	tally_check(ok, "each name in order, found, and fits its field");
	tally_check(zone_rule("") == NULL && zone_rule("Mars/Phobos") == NULL &&
	    zone_rule("america/chicago") == NULL &&
	    zone_rule("America") == NULL && zone_rule("../UTC") == NULL,
	    "a name not in the table has no rule");

	memset(f, 0, sizeof(f));
	ok = zone_ok(f);
	f[ZONE_NAME_LEN - 1] = 'x';
	ok = ok && !zone_ok(f);
	memset(f, 0, sizeof(f));
	memcpy(f, "UTC", 3);
	ok = ok && zone_ok(f);
	f[10] = 'x';
	ok = ok && !zone_ok(f);
	memset(f, 'A', sizeof(f));
	ok = ok && !zone_ok(f);
	memset(f, 0, sizeof(f));
	memcpy(f, "Mars", 4);
	tally_check(ok && !zone_ok(f), "a field: none or a name, then NULs "
	    "alone; no other name, no bytes after it, no NUL refused");

	n = zone_match("chicago", m, 3);
	ok = n == 1 && strcmp(m[0], "America/Chicago") == 0;
	n = zone_match("new y", m, 3);
	ok = ok && n == 1 && strcmp(m[0], "America/New_York") == 0;
	n = zone_match("Europe/", m, 3);
	ok = ok && n > 40 && strcmp(m[2], "Europe/Astrakhan") == 0;
	/* Part of others too, and after them: whole, so first. */
	n = zone_match("america/indiana/knox", m, 3);
	ok = ok && n == 1;
	n = zone_match("utc", m, 1);
	ok = ok && n == 1 && strcmp(m[0], "UTC") == 0;
	tally_check(ok && zone_match("", m, 3) == 0 &&
	    zone_match("nowhere", m, 3) == 0 && zone_match("a", m, 0) > 100,
	    "typed: part of a name, case aside, a space for an underscore");
}

static void
test_strftime(void)
{
	char	a[64], b[64];
	int	ok;

	(void)setenv("TZ", "XYZ-2", 1);
	tzset();
	ok = zone_strftime(a, sizeof(a), "%H:%M %Z", 1798761600) == 9 &&
	    strcmp(a, "02:00 XYZ") == 0;
	tally_check(ok, "with no zone set, libc's");
	ok = zone_set("America/Chicago") == 0 && zone_strftime(a, sizeof(a),
	    "%Y %H:%M %Z %%Z%Z", 1798761600) != 0 &&
	    strcmp(a, "2026 18:00 CST %ZCST") == 0;
	tally_check(ok, "a zone set: its time and its %%Z, %%%%Z left");
	ok = zone_set("Mars/Phobos") == -1 && zone_strftime(b, sizeof(b),
	    "%Y %H:%M %Z %%Z%Z", 1798761600) != 0 && strcmp(a, b) == 0;
	tally_check(ok, "a name not in the table refused, the zone as it was");
	ok = zone_strftime(b, 4, "%H:%M", 1798761600) == 0 && b[0] == '\0' &&
	    zone_strftime(b, sizeof(b), "a%", 0) <= 2;
	tally_check(ok, "too long for its buffer: 0 and \"\"");
	ok = zone_set("") == 0 && zone_strftime(a, sizeof(a), "%H:%M %Z",
	    1798761600) == 9 && strcmp(a, "02:00 XYZ") == 0;
	tally_check(ok, "none set again: libc's");
	(void)unsetenv("TZ");
	tzset();
}

/* The first line of path that has key, past it, into out; or its last. */
static int
file_line(const char *path, const char *key, char *out, size_t len)
{
	FILE	*f;
	char	 line[256];
	int	 got = 0;

	if ((f = fopen(path, "re")) == NULL)
		return (0);
	while (fgets(line, sizeof(line), f) != NULL) {
		line[strcspn(line, "\n")] = '\0';
		if (key != NULL && strncmp(line, key, strlen(key)) != 0)
			continue;
		(void)snprintf(out, len, "%s", line + (key != NULL ?
		    strlen(key) : 0));
		got = 1;
		if (key != NULL)
			break;
	}
	(void)fclose(f);
	return (got);
}

static void
test_tzdata(void)
{
	char		 have[256] = "", path[128], *p;
	const char	*name;
	size_t		 i;
	FILE		*f;
	int		 ok = 1;

	if (!file_line(ZONEINFO "/tzdata.zi", "# version ", have,
	    sizeof(have)) || strcmp(have, zone_release()) != 0) {
		tally_skip_note(2, "the table is tzdata %s's, this host has "
		    "%s: not compared", zone_release(), have[0] != '\0' ?
		    have : "none");
		return;
	}
	for (i = 0; (name = zone_name(i)) != NULL; i++) {
		(void)snprintf(path, sizeof(path), ZONEINFO "/%s", name);
		if (!file_line(path, NULL, have, sizeof(have)) ||
		    strcmp(have, zone_rule(name)) != 0) {
			tally_detail("%s: %s here, %s in the table", name,
			    have, zone_rule(name));
			ok = 0;
		}
	}
	tally_check(ok, "each rule is this host's tzdata's");
	ok = 0;
	if ((f = fopen(ZONEINFO "/zone.tab", "re")) != NULL) {
		for (ok = 1; fgets(have, sizeof(have), f) != NULL; ) {
			if (have[0] == '#' || (p = strchr(have, '\t')) ==
			    NULL || (p = strchr(p + 1, '\t')) == NULL)
				continue;
			p++;
			p[strcspn(p, "\t\n")] = '\0';
			if (zone_rule(p) == NULL) {
				tally_detail("%s: not in the table", p);
				ok = 0;
			}
		}
		(void)fclose(f);
	}
	tally_check(ok && zone_rule("UTC") != NULL, "zone.tab's names and UTC: "
	    "else make -C lib/libcompat zone-tab");
}

int
main(void)
{
	tally_plan(29);
	test_told();
	test_rules();
	test_bad();
	test_names();
	test_strftime();
	test_tzdata();
	return (tally_done());
}
