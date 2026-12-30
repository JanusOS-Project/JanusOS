// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the limits of a date edited in Settings (wm/settings/datemath.c): the days of every
 * month of every year there is, and a day kept within its month at both ends.
 */
#include "harness.h"

#include "settings/datemath.h"

void test_datemath(void)
{
	static const int32_t days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	int32_t total = 0;

	CHECK_EQ(DATE_YEAR_FIRST, 2000);
	CHECK_EQ(DATE_YEAR_LAST, 2099);
	for (int32_t year = DATE_YEAR_FIRST; year <= DATE_YEAR_LAST; year++) {
		for (int32_t month = 1; month <= 12; month++) {
			total += date_month_days(year, month);
			if (month != 2)
				CHECK_EQ(date_month_days(year, month), days[month - 1]);
		}
	}
	/* 2000-01-01 to 2100-01-01 */
	CHECK_EQ(total, 36525);
	CHECK_EQ(date_month_days(2000, 2), 29);
	CHECK_EQ(date_month_days(2001, 2), 28);
	CHECK_EQ(date_month_days(2024, 2), 29);
	CHECK_EQ(date_month_days(2026, 2), 28);
	CHECK_EQ(date_month_days(2096, 2), 29);
	CHECK_EQ(date_month_days(2099, 2), 28);

	/* The month's last day stays, and one after it comes back to it */
	CHECK_EQ(date_clamp_day(2026, 1, 31), 31);
	CHECK_EQ(date_clamp_day(2026, 2, 31), 28);
	CHECK_EQ(date_clamp_day(2026, 2, 28), 28);
	CHECK_EQ(date_clamp_day(2028, 2, 31), 29);
	CHECK_EQ(date_clamp_day(2028, 2, 29), 29);
	CHECK_EQ(date_clamp_day(2027, 2, 29), 28);
	CHECK_EQ(date_clamp_day(2026, 4, 31), 30);
	CHECK_EQ(date_clamp_day(2099, 12, 31), 31);
	/* At the first */
	CHECK_EQ(date_clamp_day(2000, 1, 1), 1);
	CHECK_EQ(date_clamp_day(2000, 1, 0), 1);
	CHECK_EQ(date_clamp_day(2000, 1, -5), 1);
}
