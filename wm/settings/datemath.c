// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The days of a month and the clamp of a day to them, for the Date & Time page's edit.
 */

#include "datemath.h"

int32_t date_month_days(int32_t year, int32_t month)
{
	/* Within the limits every fourth year is a leap year, 2000 included */
	if (month == 2)
		return year % 4 == 0 ? 29 : 28;
	return month == 4 || month == 6 || month == 9 || month == 11 ? 30 : 31;
}

int32_t date_clamp_day(int32_t year, int32_t month, int32_t day)
{
	int32_t days = date_month_days(year, month);

	if (day < 1)
		return 1;
	return day > days ? days : day;
}
