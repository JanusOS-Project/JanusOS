/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The civil calendar, for the time service and its zone table: UTC seconds to a local date and
 * time, and days since 1970-01-01 to and from a date. Pure computation, on the proleptic
 * Gregorian calendar, with no state; the tests call it directly.
 */
#ifndef SERVICES_TIME_CIVIL_H
#define SERVICES_TIME_CIVIL_H

#include "datacenter/topics/time.h"

#include <stdint.h>

/*
 * Fill out's epoch, utc_offset_min and local date and time (year to minute, and weekday) from
 * utc_s, seconds since 1970-01-01 00:00 UTC, and the local offset from UTC in minutes. The rest
 * of out is left as it was.
 */
void time_civil(int64_t utc_s, int16_t utc_offset_min, struct dc_time_clock *out);

/* Days from 1970-01-01 to year-month-day, negative before it; month 1 to 12 */
int64_t time_days_from_civil(int year, int month, int day);

/* The day of the week of a day counted as above: 0 is Sunday */
int time_weekday(int64_t days);

#endif /* SERVICES_TIME_CIVIL_H */
