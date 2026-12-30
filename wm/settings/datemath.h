/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The limits of a date edited in Settings: the years there are, the days of a month in them, and
 * a day kept within its month. Pure computation with no state; the tests call it directly. The
 * time service has the calendar and the time zone (services/time/), which an edit needs none of.
 */

#ifndef JANUS_WM_SETTINGS_DATEMATH_H
#define JANUS_WM_SETTINGS_DATEMATH_H

#include <stdint.h>

/* The years an edit can have, both included */
#define DATE_YEAR_FIRST 2000
#define DATE_YEAR_LAST	2099

/* The days of a month, 1 to 12, of a year within the limits */
int32_t date_month_days(int32_t year, int32_t month);

/* day, no less than 1 and no more than the days of that month */
int32_t date_clamp_day(int32_t year, int32_t month, int32_t day);

#endif /* JANUS_WM_SETTINGS_DATEMATH_H */
