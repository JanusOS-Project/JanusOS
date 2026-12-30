// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time service's calendar: UTC seconds and an offset to a local date and time, and days
 * since 1970 both ways. The expected values were worked out apart from the code, with Python's
 * datetime.
 */
#include "harness.h"

#include "time/civil.h"

#include <string.h>

struct civil_case {
	int64_t utc_s;
	int16_t offset_min;
	uint16_t year;
	uint8_t month, day, weekday, hour, minute;
};

static const struct civil_case civil_cases[] = {
	/* The simulator's default time, a Tuesday */
	{ 1793700540LL, 0, 2026, 11, 3, 2, 10, 9 },
	/* The last second of a year */
	{ 1798761599LL, 0, 2026, 12, 31, 4, 23, 59 },
	/* Into the next year by the offset alone */
	{ 1798759800LL, 60, 2027, 1, 1, 5, 0, 30 },
	/* Into the next month by the offset alone */
	{ 1777591800LL, 60, 2026, 5, 1, 5, 0, 30 },
	{ 1709208000LL, 0, 2024, 2, 29, 4, 12, 0 },
	/* 2000 is a leap year, being divisible by 400 */
	{ 951804000LL, 0, 2000, 2, 29, 2, 6, 0 },
	/* 2100 is not, being divisible by 100: 28 February is followed by 1 March */
	{ 4107542399LL, 0, 2100, 2, 28, 0, 23, 59 },
	{ 4107542400LL, 0, 2100, 3, 1, 1, 0, 0 },
	/* Behind UTC, into the day before */
	{ 1793674800LL, -300, 2026, 11, 2, 1, 22, 0 },
	/* A half-hour offset, into the day after */
	{ 1793736000LL, 330, 2026, 11, 4, 3, 1, 30 },
	{ 0LL, 0, 1970, 1, 1, 4, 0, 0 },
	/* Local time before 1970 */
	{ 0LL, -300, 1969, 12, 31, 3, 19, 0 },
	/* The last second epoch holds */
	{ 4294967295LL, 0, 2106, 2, 7, 0, 6, 28 },
};

void test_time_civil(void)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(civil_cases); i++) {
		const struct civil_case *k = &civil_cases[i];
		struct dc_time_clock c;

		memset(&c, 0xa5, sizeof(c));
		time_civil(k->utc_s, k->offset_min, &c);
		CHECK_EQ(c.epoch, (uint32_t)k->utc_s);
		CHECK_EQ(c.utc_offset_min, k->offset_min);
		CHECK_EQ(c.year, k->year);
		CHECK_EQ(c.month, k->month);
		CHECK_EQ(c.day, k->day);
		CHECK_EQ(c.weekday, k->weekday);
		CHECK_EQ(c.hour, k->hour);
		CHECK_EQ(c.minute, k->minute);
	}
}

void test_time_days(void)
{
	CHECK_EQ(time_days_from_civil(1970, 1, 1), 0);
	CHECK_EQ(time_days_from_civil(1969, 12, 31), -1);
	CHECK_EQ(time_days_from_civil(1900, 1, 1), -25567);
	CHECK_EQ(time_days_from_civil(2000, 3, 1), 11017);
	CHECK_EQ(time_days_from_civil(2100, 3, 1), 47541);
	/* Thursday, Wednesday, and a Monday before 1970 */
	CHECK_EQ(time_weekday(0), 4);
	CHECK_EQ(time_weekday(-1), 3);
	CHECK_EQ(time_weekday(-25567), 1);
	/* Every day from 1968 to 2032 goes round both ways */
	for (int64_t d = time_days_from_civil(1968, 1, 1); d < time_days_from_civil(2032, 1, 1);
	     d++) {
		struct dc_time_clock c;

		time_civil(d * 86400, 0, &c);
		if (time_days_from_civil(c.year, c.month, c.day) != d) {
			CHECK_EQ(time_days_from_civil(c.year, c.month, c.day), d);
			break;
		}
	}
}
