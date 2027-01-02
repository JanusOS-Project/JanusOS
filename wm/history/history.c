// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A history of the health service, read whole, and its local days, see history.h.
 */

#include "history.h"

#include "datacenter/topics/health.h"

#define DAY_S 86400
/* The farthest a local time is ahead of UTC, in s */
#define AHEAD_S (14 * 3600)
/* Room for 32 buckets of 12 bytes: a week has some 20 times as many at the most */
#define PAGE_BYTES 384

int32_t wm_history_day(uint32_t at, int offset_min, uint8_t *hour)
{
	/* Seconds since 1970-01-01 00:00 on a clock there */
	int64_t local = (int64_t)at + offset_min * 60;
	int32_t day = (int32_t)((local >= 0 ? local : local - (DAY_S - 1)) / DAY_S);

	if (hour)
		*hour = (uint8_t)((local - (int64_t)day * DAY_S) / 3600);
	return day;
}

uint32_t wm_history_from(int32_t day)
{
	int64_t from = (int64_t)day * DAY_S - AHEAD_S;

	return from > 0 ? (uint32_t)from : 0;
}

uint8_t wm_history_weekday(int32_t day)
{
	/* 1970-01-01 was a Thursday. The days here may begin before it */
	return (uint8_t)(((day + 4) % 7 + 7) % 7);
}

uint8_t wm_history_date_weekday(uint32_t date)
{
	/* How far the first of a month is from that of March, in weeks left out, with January and
	 * February those of the year before */
	static const uint8_t months[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
	uint32_t year = date / 10000, month = date / 100 % 100, day = date % 100;

	if (month < 1 || month > DC_ARRAY_SIZE(months) || !year)
		return 0;
	year -= month < 3;
	return (uint8_t)((year + year / 4 - year / 100 + year / 400 + months[month - 1] + day) % 7);
}

bool wm_history_read(const struct dc_topic *query, uint32_t from, size_t size,
		     void (*add)(void *user, const void *buckets, size_t count), void *user)
{
	struct {
		struct dc_health_history head;
		uint32_t buckets[PAGE_BYTES / sizeof(uint32_t)];
	} page;
	uint32_t id = 0;

	for (;;) {
		if (dc_query(query, &from, sizeof(from), &page, sizeof(page), NULL) != DC_OK)
			return false;
		if (id && page.head.id != id)
			return false;
		id = page.head.id;
		add(user, page.buckets,
		    page.head.count < sizeof(page.buckets) / size ? page.head.count :
								    sizeof(page.buckets) / size);
		if (!page.head.more)
			return true;
		if (page.head.next <= from)
			return false;
		from = page.head.next;
	}
}
