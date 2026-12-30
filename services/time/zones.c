// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time zone table. A zone is a line: its offset in standard time, in summer time, and the
 * rule that says when summer time is on. No tzdata and no POSIX TZ rules: a zone is added as a
 * line here, and the interface stays when the table one day gives way to a real zone database.
 * What says its offset in its name needs no line.
 */
#include "time/zones.h"

#include "time/civil.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

struct time_zone {
	/* IANA name */
	const char *name;
	int16_t std_offset_min;
	int16_t dst_offset_min;
	/* Whether summer time is on at utc_s; NULL for a zone without it */
	bool (*in_dst)(int64_t utc_s);
};

/* 01:00 UTC on the last Sunday of a month of 31 days */
static int64_t last_sunday_1am(int year, int month)
{
	int64_t days = time_days_from_civil(year, month, 31);

	days -= time_weekday(days);
	return days * 86400 + 3600;
}

/*
 * The EU's rule, the UK's too: summer time from 01:00 UTC on the last Sunday of March to 01:00
 * UTC on the last Sunday of October, at the same moment everywhere it applies
 */
static bool eu_dst(int64_t utc_s)
{
	struct dc_time_clock c;

	/* The UTC year: both changes are well away from the new year */
	time_civil(utc_s, 0, &c);
	return utc_s >= last_sunday_1am(c.year, 3) && utc_s < last_sunday_1am(c.year, 10);
}

static const struct time_zone zones[] = {
	{ "Europe/London", 0, 60, eu_dst },
	/* A zone more is a line more, e.g. { "Europe/Paris", 60, 120, eu_dst } */
};

/* The longest offset there is, in minutes: Kiribati's */
#define OFFSET_MAX (14 * 60)

/* The number two digits make, or -1 */
static int two_digits(const char *s)
{
	if (s[0] < '0' || s[0] > '9' || s[1] < '0' || s[1] > '9')
		return -1;
	return (s[0] - '0') * 10 + s[1] - '0';
}

/* "UTC+hh:mm" or "UTC-hh:mm", and nothing else: 0, or -1 */
static int fixed_offset(const char *zone, int16_t *offset_min)
{
	int hours, minutes, total;

	if (strlen(zone) != sizeof("UTC+hh:mm") - 1 || strncmp(zone, "UTC", 3) != 0 ||
	    (zone[3] != '+' && zone[3] != '-') || zone[6] != ':')
		return -1;
	hours = two_digits(&zone[4]);
	minutes = two_digits(&zone[7]);
	if (hours < 0 || minutes < 0 || minutes > 59)
		return -1;
	total = hours * 60 + minutes;
	if (total > OFFSET_MAX)
		return -1;
	*offset_min = (int16_t)(zone[3] == '-' ? -total : total);
	return 0;
}

static const struct time_zone *find(const char *zone)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(zones); i++) {
		if (strcmp(zones[i].name, zone) == 0)
			return &zones[i];
	}
	return NULL;
}

bool time_zone_named(const char *zone)
{
	return find(zone) != NULL;
}

int time_zone_offset(const char *zone, int64_t utc_s, int16_t *offset_min)
{
	const struct time_zone *z = find(zone);

	if (z == NULL)
		return fixed_offset(zone, offset_min);
	*offset_min = z->in_dst && z->in_dst(utc_s) ? z->dst_offset_min : z->std_offset_min;
	return 0;
}

/*
 * A day either side of local_s the offsets are those before and after a change near it, if there
 * is one: changes are months apart, and an offset is less than a day. A moment is right when the
 * offset it was worked out with is the one in force then.
 */
int time_zone_utc(const char *zone, int64_t local_s, int64_t *utc_s)
{
	int64_t first, second;
	int16_t before, after, off;

	if (time_zone_offset(zone, local_s - 86400, &before) != 0)
		return -1;
	time_zone_offset(zone, local_s + 86400, &after);
	first = local_s - before * 60;
	second = local_s - after * 60;
	time_zone_offset(zone, first, &off);
	*utc_s = first;
	if (off != before) {
		time_zone_offset(zone, second, &off);
		if (off == after)
			*utc_s = second;
	}
	return 0;
}
