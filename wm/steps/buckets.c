// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The hours and the days of the steps, see buckets.h.
 */

#include "buckets.h"

#include <string.h>

#define DAY_S 86400
/* The farthest a local time is ahead of UTC, in s */
#define AHEAD_S (14 * 3600)

/* The local time of a moment, in seconds since 1970-01-01 00:00 on a clock there. Below 0 just
 * after the epoch, west of Greenwich */
static int64_t local(uint32_t at, int offset_min)
{
	return (int64_t)at + offset_min * 60;
}

/* The day of a local time */
static int32_t day_of(int64_t at)
{
	return (int32_t)((at >= 0 ? at : at - (DAY_S - 1)) / DAY_S);
}

static uint32_t plus(uint32_t a, uint32_t b)
{
	return a + b < a ? UINT32_MAX : a + b;
}

void steps_sums_begin(struct steps_sums *s, uint32_t now, int offset_min)
{
	memset(s, 0, sizeof(*s));
	s->today = day_of(local(now, offset_min));
}

uint32_t steps_sums_from(const struct steps_sums *s)
{
	int64_t from = (int64_t)(s->today - (STEPS_DAYS - 1)) * DAY_S - AHEAD_S;

	return from > 0 ? (uint32_t)from : 0;
}

void steps_sums_add(struct steps_sums *s, const struct dc_health_bucket *buckets, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		const struct dc_health_bucket *b = &buckets[i];
		int64_t at = local(b->start, b->utc_offset_min);
		int32_t day = day_of(at), ago = s->today - day;

		if (ago < 0 || ago >= STEPS_DAYS)
			continue;
		s->days[STEPS_DAYS - 1 - ago] = plus(s->days[STEPS_DAYS - 1 - ago], b->steps);
		if (ago == 0) {
			uint32_t *hour = &s->hours[(at - (int64_t)day * DAY_S) / 3600];

			*hour = plus(*hour, b->steps);
		}
	}
}

uint8_t steps_weekday(const struct steps_sums *s, size_t i)
{
	/* 1970-01-01 was a Thursday. The days here may begin before it */
	int32_t day = s->today - (STEPS_DAYS - 1) + (int32_t)i;

	return (uint8_t)(((day + 4) % 7 + 7) % 7);
}

int steps_best_hour(const struct steps_sums *s)
{
	int best = -1;

	for (int i = 0; i < STEPS_HOURS; i++)
		if (s->hours[i] > (best < 0 ? 0 : s->hours[best]))
			best = i;
	return best;
}

uint32_t steps_mean(const struct steps_sums *s)
{
	uint64_t sum = 0;
	uint32_t days = 0;

	for (size_t i = 0; i < STEPS_DAYS; i++) {
		sum += s->days[i];
		if (sum)
			days++;
	}
	return days ? (uint32_t)((sum + days / 2) / days) : 0;
}

uint32_t steps_scale(uint32_t most)
{
	static const uint16_t scales[] = { 1000, 2000,	3000,  4000,  6000,
					   8000, 10000, 20000, 40000, 60000 };

	for (size_t i = 0; i < DC_ARRAY_SIZE(scales); i++)
		if (most <= scales[i])
			return scales[i];
	/* More than a series can hold: every bar that high is a full one */
	return scales[DC_ARRAY_SIZE(scales) - 1];
}
