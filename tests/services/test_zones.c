// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time zone table. London changes at 01:00 UTC on the last Sunday of March and of October;
 * the moments here are those of 2026, 2027 and 2028, a leap year, worked out with Python's
 * datetime, the local times with zoneinfo, whose first choice the zone table's is.
 */
#include "harness.h"

#include "time/zones.h"

#include "datacenter/topics/time.h"

#include <string.h>

/* When summer time starts and ends in London */
static const int64_t london_changes[][2] = {
	{ 1774746000LL, 1792890000LL }, /* 2026-03-29, 2026-10-25 */
	{ 1806195600LL, 1824944400LL }, /* 2027-03-28, 2027-10-31 */
	{ 1837645200LL, 1856394000LL }, /* 2028-03-26, 2028-10-29 */
};

static int16_t london(int64_t utc_s)
{
	int16_t off = 1234;

	CHECK_EQ(time_zone_offset("Europe/London", utc_s, &off), 0);
	return off;
}

void test_time_zones(void)
{
	int16_t off = 1234;

	for (size_t i = 0; i < DC_ARRAY_SIZE(london_changes); i++) {
		CHECK_EQ(london(london_changes[i][0] - 1), 0);
		CHECK_EQ(london(london_changes[i][0]), 60);
		CHECK_EQ(london(london_changes[i][1] - 1), 60);
		CHECK_EQ(london(london_changes[i][1]), 0);
	}
	/* The new year, 2026-12-31 23:59:59 and 2027-01-01 00:00:00 UTC, is in winter */
	CHECK_EQ(london(1798761599LL), 0);
	CHECK_EQ(london(1798761600LL), 0);
	/* 2026-07-01 and 2026-01-15 */
	CHECK_EQ(london(1782864000LL), 60);
	CHECK_EQ(london(1768435200LL), 0);
	/* The default zone is in the table */
	CHECK_EQ(time_zone_offset(CONFIG_JANUS_TIME_DEFAULT_ZONE, 1793700540LL, &off), 0);

	/* A zone the table does not have leaves the offset alone */
	off = 1234;
	CHECK_EQ(time_zone_offset("Europe/Paris", 1782864000LL, &off), -1);
	CHECK_EQ(off, 1234);
	CHECK_EQ(time_zone_offset("", 1782864000LL, &off), -1);
	CHECK_EQ(off, 1234);
	CHECK(time_zone_named("Europe/London"));
	CHECK(!time_zone_named("Europe/Paris"));
}

/* A zone that is only an offset, the same all year */
void test_time_zones_fixed(void)
{
	static const struct {
		const char *zone;
		int16_t offset_min;
	} good[] = {
		{ "UTC+00:00", 0 },    { "UTC-00:00", 0 },   { "UTC+08:00", 480 },
		{ "UTC-03:30", -210 }, { "UTC+05:45", 345 }, { "UTC+14:00", 840 },
		{ "UTC-14:00", -840 },
	};
	static const char *const bad[] = {
		"UTC",	     "UTC+8",	  "UTC+8:00",	"UTC+08:0",  "UTC+08:000",
		"UTC08:00",  "UTC 08:00", "utc+08:00",	"UTC+0800",  "UTC+08.00",
		"UTC+14:01", "UTC-14:01", "UTC+99:00",	"UTC+08:60", "UTC+ 8:00",
		"UTC+0a:00", "UTC+08:-1", "UTC+08:00 ", "GMT+08:00",
	};
	struct dc_time_zone_key key = { .zone = "Europe/London", .epoch = 1782864000u };
	struct dc_time_zone z;
	int64_t utc = 0;
	int16_t off;

	for (size_t i = 0; i < DC_ARRAY_SIZE(good); i++) {
		off = 1234;
		CHECK_EQ(time_zone_offset(good[i].zone, 1782864000LL, &off), 0);
		CHECK_EQ(off, good[i].offset_min);
		CHECK_EQ(time_zone_offset(good[i].zone, 1768435200LL, &off), 0);
		CHECK_EQ(off, good[i].offset_min);
		CHECK(!time_zone_named(good[i].zone));
	}
	for (size_t i = 0; i < DC_ARRAY_SIZE(bad); i++) {
		off = 1234;
		CHECK_EQ(time_zone_offset(bad[i], 1782864000LL, &off), -1);
		CHECK_EQ(off, 1234);
	}
	CHECK_EQ(time_zone_utc("UTC-03:30", 1782864000LL, &utc), 0);
	CHECK_EQ(utc, 1782864000LL + 210 * 60);

	/* What the other layers can ask: the zones by name only */
	CHECK_EQ(dc_query(&dc_time_zone, &key, sizeof(key), &z, sizeof(z), NULL), DC_OK);
	CHECK_EQ(z.utc_offset_min, 60);
	snprintf(key.zone, sizeof(key.zone), "UTC+08:00");
	CHECK_EQ(dc_query(&dc_time_zone, &key, sizeof(key), &z, sizeof(z), NULL), DC_ENODATA);
	memset(key.zone, 'A', sizeof(key.zone));
	CHECK_EQ(dc_query(&dc_time_zone, &key, sizeof(key), &z, sizeof(z), NULL), DC_EINVAL);
}

struct local_case {
	/* What a clock in London reads, in seconds as if it were UTC, and the moment it does */
	int64_t local_s, utc_s;
};

static const struct local_case local_cases[] = {
	/* 2026-11-03 10:09 in winter, 2027-07-01 10:00 in summer, a leap day */
	{ 1793700540LL, 1793700540LL },
	{ 1814436000LL, 1814432400LL },
	{ 1835438400LL, 1835438400LL },
	/* 2027-03-28: 00:59, the last minute of winter time, and 02:00, the first of summer time */
	{ 1806195540LL, 1806195540LL },
	{ 1806199200LL, 1806195600LL },
	/* 01:00, 01:30 and 01:59, which no clock reads: the moments one reads 02:00 to 02:59 */
	{ 1806195600LL, 1806195600LL },
	{ 1806197400LL, 1806197400LL },
	{ 1806199140LL, 1806199140LL },
	/* 2027-10-31: 00:59 and 01:00, then 01:30 and 01:59, which come again, and 02:00 */
	{ 1824944340LL, 1824940740LL },
	{ 1824944400LL, 1824940800LL },
	{ 1824946200LL, 1824942600LL },
	{ 1824947940LL, 1824944340LL },
	{ 1824948000LL, 1824948000LL },
	/* 2000-01-01 00:00 and 2099-12-31 23:59, the ends of what time/set_local takes */
	{ 946684800LL, 946684800LL },
	{ 4102444740LL, 4102444740LL },
};

void test_time_zone_utc(void)
{
	int64_t utc = 1234;

	for (size_t i = 0; i < DC_ARRAY_SIZE(local_cases); i++) {
		CHECK_EQ(time_zone_utc("Europe/London", local_cases[i].local_s, &utc), 0);
		CHECK_EQ(utc, local_cases[i].utc_s);
	}
	utc = 1234;
	CHECK_EQ(time_zone_utc("Europe/Paris", 1793700540LL, &utc), -1);
	CHECK_EQ(utc, 1234);
}
