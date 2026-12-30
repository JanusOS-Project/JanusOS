// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The civil calendar: dates counted in days since 1970-01-01, both ways.
 *
 * Both directions count in 400-year eras starting on 1 March, so that the leap day is the last
 * day of its year: an era is always 146097 days, and within a year starting in March the months
 * have the same lengths every year until February. This is the well-known method of Howard
 * Hinnant's "chrono-compatible low-level date algorithms".
 */
#include "time/civil.h"

#define SECS_PER_DAY 86400
#define DAYS_PER_ERA 146097
/* 0000-03-01 to 1970-01-01 */
#define EPOCH_SHIFT 719468

/* Division rounding towards minus infinity, for times and days before 1970 */
static int64_t floor_div(int64_t a, int64_t b)
{
	int64_t q = a / b;

	if ((a % b != 0) && ((a < 0) != (b < 0)))
		q--;
	return q;
}

int64_t time_days_from_civil(int year, int month, int day)
{
	int64_t y = month <= 2 ? year - 1 : year;
	int64_t era = floor_div(y, 400);
	/* Year of the era, 0 to 399 */
	int64_t yoe = y - era * 400;
	/* Months counted from March: 0 is March, 11 February */
	int64_t mp = month > 2 ? month - 3 : month + 9;
	/* Day of the year from 1 March: (153 * mp + 2) / 5 is the days before month mp */
	int64_t doy = (153 * mp + 2) / 5 + day - 1;
	/* Day of the era: a leap day every 4 years but every 100, and every 400 again */
	int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;

	return era * DAYS_PER_ERA + doe - EPOCH_SHIFT;
}

/* 1970-01-01 was a Thursday */
int time_weekday(int64_t days)
{
	int64_t w = (days + 4) % 7;

	return (int)(w < 0 ? w + 7 : w);
}

/* The inverse of time_days_from_civil() */
static void civil_from_days(int64_t days, int *year, int *month, int *day)
{
	int64_t z = days + EPOCH_SHIFT;
	int64_t era = floor_div(z, DAYS_PER_ERA);
	int64_t doe = z - era * DAYS_PER_ERA;
	/* Year of the era: doe less the leap days before it is whole years of 365 days */
	int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	int64_t mp = (5 * doy + 2) / 153;
	int m = (int)(mp < 10 ? mp + 3 : mp - 9);

	*day = (int)(doy - (153 * mp + 2) / 5 + 1);
	*month = m;
	*year = (int)(yoe + era * 400 + (m <= 2));
}

void time_civil(int64_t utc_s, int16_t utc_offset_min, struct dc_time_clock *out)
{
	int64_t local = utc_s + (int64_t)utc_offset_min * 60;
	int64_t days = floor_div(local, SECS_PER_DAY);
	int64_t sod = local - days * SECS_PER_DAY;
	int year, month, day;

	civil_from_days(days, &year, &month, &day);
	out->epoch = (uint32_t)utc_s;
	out->utc_offset_min = utc_offset_min;
	out->year = (uint16_t)year;
	out->month = (uint8_t)month;
	out->day = (uint8_t)day;
	out->weekday = (uint8_t)time_weekday(days);
	out->hour = (uint8_t)(sod / 3600);
	out->minute = (uint8_t)(sod / 60 % 60);
}
