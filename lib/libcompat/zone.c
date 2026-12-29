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
 * zone.c -- the time zones, with no zone file (zone.h).
 */

#include "zone.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "zone_tab.h"

#define ZONES		(sizeof(zones) / sizeof(zones[0]))
#define HOUR		3600
#define DAY		86400

/* The end of a change to or from summer time: Mm.w.d/time. */
struct change {
	int	mon;	/* 1 to 12 */
	int	week;	/* 1 to 5, 5 the month's last */
	int	wday;	/* 0, Sunday, to 6 */
	long	at;	/* s from that day's midnight, below 0 too */
};

/* zone_strftime's zone and rule; NULL: libc's. */
static const char	*here;

const char *
zone_release(void)
{
	return (ZONE_RELEASE);
}

const char *
zone_name(size_t i)
{
	return (i < ZONES ? zones[i].name : NULL);
}

static int
zone_cmp(const void *key, const void *z)
{
	return (strcmp(key, ((const struct zone *)z)->name));
}

static const struct zone *
zone_get(const char *name)
{
	return (bsearch(name, zones, ZONES, sizeof(zones[0]), zone_cmp));
}

const char *
zone_find(const char *name)
{
	const struct zone	*z = zone_get(name);

	return (z != NULL ? z->name : NULL);
}

const char *
zone_rule(const char *name)
{
	const struct zone	*z = zone_get(name);

	return (z != NULL ? z->rule : NULL);
}

int
zone_ok(const char *field)
{
	size_t	i, n = strnlen(field, ZONE_NAME_LEN);

	for (i = n; i < ZONE_NAME_LEN; i++)
		if (field[i] != '\0')
			return (0);
	return (n < ZONE_NAME_LEN && (n == 0 || zone_rule(field) != NULL));
}

size_t
zone_match(const char *typed, const char **out, size_t max)
{
	char		want[ZONE_NAME_LEN];
	size_t		i, k, n = 0, len = strlen(typed);
	const char	*p;

	if (len == 0 || len >= sizeof(want))
		return (0);
	for (i = 0; i <= len; i++)
		want[i] = typed[i] == ' ' ? '_' : typed[i];
	for (i = 0; i < ZONES; i++) {
		for (p = zones[i].name; *p != '\0' &&
		    strncasecmp(p, want, len) != 0; p++)
			;
		if (*p == '\0')
			continue;
		if (strcasecmp(zones[i].name, want) == 0) {
			/* The whole name: before those already found. */
			for (k = n < max ? n : max - 1; max > 0 && k > 0; k--)
				out[k] = out[k - 1];
			if (max > 0)
				out[0] = zones[i].name;
		} else if (n < max)
			out[n] = zones[i].name;
		n++;
	}
	return (n);
}

/* Digits at *p, past them, into *v: 0, or -1 for none or over 3. */
static int
rule_num(const char **p, int *v)
{
	int	n;

	for (*v = 0, n = 0; **p >= '0' && **p <= '9'; (*p)++, n++) {
		if (n == 3)
			return (-1);
		*v = *v * 10 + (**p - '0');
	}
	return (n > 0 ? 0 : -1);
}

/* [+-]h[:m[:s]] at *p, past it, into *s, seconds: 0, or -1. */
static int
rule_time(const char **p, long *s)
{
	int	v, neg = **p == '-';
	long	unit;

	if (**p == '-' || **p == '+')
		(*p)++;
	for (*s = 0, unit = HOUR; ; unit /= 60, (*p)++) {
		if (rule_num(p, &v) != 0)
			return (-1);
		*s += v * unit;
		if (**p != ':' || unit == 1)
			break;
	}
	if (neg)
		*s = -*s;
	return (0);
}

/* A name at *p, letters or <...>, past it, into out: 0, or -1. */
static int
rule_abbrev(const char **p, char out[ZONE_ABBREV_LEN])
{
	int	quoted = **p == '<';
	size_t	n;

	if (quoted)
		(*p)++;
	n = strspn(*p, quoted ? "+-0123456789"
	    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz" :
	    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz");
	if (n == 0 || n >= ZONE_ABBREV_LEN)
		return (-1);
	memcpy(out, *p, n);
	out[n] = '\0';
	*p += n;
	return (quoted && *(*p)++ != '>' ? -1 : 0);
}

/* ,Mm.w.d[/time] at *p, past it, into c: 0, or -1. */
static int
rule_change(const char **p, struct change *c)
{
	if (*(*p)++ != ',' || *(*p)++ != 'M' ||
	    rule_num(p, &c->mon) != 0 || *(*p)++ != '.' ||
	    rule_num(p, &c->week) != 0 || *(*p)++ != '.' ||
	    rule_num(p, &c->wday) != 0 || c->mon < 1 || c->mon > 12 ||
	    c->week < 1 || c->week > 5 || c->wday > 6)
		return (-1);
	c->at = 2 * HOUR;
	if (**p != '/')
		return (0);
	(*p)++;
	return (rule_time(p, &c->at));
}

/* The days from 1970 to the first of mon (1 to 13) of year. */
static int64_t
days_to(int64_t year, int mon)
{
	static const int	before[] = { 0, 31, 59, 90, 120, 151, 181,
				    212, 243, 273, 304, 334 };
	int64_t			y;

	if (mon == 13) {
		year++;
		mon = 1;
	}
	y = year - 1;		/* the leap days of the years before */
	return ((year - 1970) * 365 + (y / 4 - y / 100 + y / 400) -
	    (1969 / 4 - 1969 / 100 + 1969 / 400) + before[mon - 1] +
	    (mon > 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)));
}

/* When c is in year, as its clock says it: s from 1970. */
static int64_t
change_at(const struct change *c, int64_t year)
{
	int64_t	first = days_to(year, c->mon), next = days_to(year, c->mon + 1);
	int64_t	day;

	/* 1970-01-01 was a Thursday, 4. */
	day = first + (c->wday - (first + 4) % 7 + 7) % 7 + (c->week - 1) * 7;
	if (day >= next)
		day -= 7;
	return (day * DAY + c->at);
}

int
zone_time(const char *rule, time_t t, struct tm *tm,
    char abbrev[ZONE_ABBREV_LEN])
{
	struct change	 on, off;	/* to and from the second name */
	char		 name[2][ZONE_ABBREV_LEN];
	const char	*p = rule;
	long		 west[2];	/* s to add for UTC, as POSIX has it */
	int64_t		 from, to;
	time_t		 local;
	int		 dst = 0;

	if (rule_abbrev(&p, name[0]) != 0 || rule_time(&p, &west[0]) != 0)
		return (-1);
	if (*p != '\0') {
		if (rule_abbrev(&p, name[1]) != 0)
			return (-1);
		west[1] = west[0] - HOUR;
		if (*p != ',' && rule_time(&p, &west[1]) != 0)
			return (-1);
		if (rule_change(&p, &on) != 0 || rule_change(&p, &off) != 0 ||
		    *p != '\0')
			return (-1);
		local = t - west[0];
		if (gmtime_r(&local, tm) == NULL)
			return (-1);
		from = change_at(&on, tm->tm_year + 1900LL) + west[0];
		to = change_at(&off, tm->tm_year + 1900LL) + west[1];
		/* South of the equator it is on over the new year. */
		dst = from < to ? t >= from && t < to : t >= from || t < to;
	}
	local = t - west[dst];
	if (gmtime_r(&local, tm) == NULL)
		return (-1);
	tm->tm_isdst = dst;
	tm->tm_gmtoff = -west[dst];
	memcpy(abbrev, name[dst], ZONE_ABBREV_LEN);
	return (0);
}

int
zone_set(const char *name)
{
	const char	*rule = NULL;

	if (name[0] != '\0' && (rule = zone_rule(name)) == NULL)
		return (-1);
	here = rule;
	return (0);
}

size_t
zone_strftime(char *buf, size_t len, const char *fmt, time_t t)
{
	struct tm	 tm;
	char		 abbrev[ZONE_ABBREV_LEN];
	char		*own = NULL, *o;
	const char	*f;
	size_t		 n;

	if (len == 0)
		return (0);
	buf[0] = '\0';
	if (here == NULL) {
		if (localtime_r(&t, &tm) == NULL)
			return (0);
	} else {
		/*
		 * %Z said here: musl's strftime says "" for a name that is
		 * not libc's own zone's.  An abbreviation has no %.
		 */
		if (zone_time(here, t, &tm, abbrev) != 0 || (own =
		    malloc(strlen(fmt) * ZONE_ABBREV_LEN + 1)) == NULL)
			return (0);
		tm.tm_zone = abbrev;
		for (f = fmt, o = own; *f != '\0'; f++) {
			if (*f == '%' && f[1] == 'Z') {
				memcpy(o, abbrev, strlen(abbrev));
				o += strlen(abbrev);
				f++;
				continue;
			}
			*o++ = *f;
			if (*f == '%' && f[1] != '\0')
				*o++ = *++f;
		}
		*o = '\0';
	}
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
	n = strftime(buf, len, own != NULL ? own : fmt, &tm);
#pragma GCC diagnostic pop
	free(own);
	if (n == 0)
		buf[0] = '\0';
	return (n);
}
