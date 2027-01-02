// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The hours and the days of the steps, see buckets.h.
 */

#include "buckets.h"

#include <string.h>

static uint32_t plus(uint32_t a, uint32_t b)
{
	return a + b < a ? UINT32_MAX : a + b;
}

void steps_sums_begin(struct steps_sums *s, uint32_t now, int offset_min)
{
	memset(s, 0, sizeof(*s));
	s->today = wm_history_day(now, offset_min, NULL);
}

uint32_t steps_sums_from(const struct steps_sums *s)
{
	return wm_history_from(s->today - (STEPS_DAYS - 1));
}

void steps_sums_add(struct steps_sums *s, const struct dc_health_bucket *buckets, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		const struct dc_health_bucket *b = &buckets[i];
		uint8_t hour;
		int32_t ago = s->today - wm_history_day(b->start, b->utc_offset_min, &hour);

		if (ago < 0 || ago >= STEPS_DAYS)
			continue;
		s->days[STEPS_DAYS - 1 - ago] = plus(s->days[STEPS_DAYS - 1 - ago], b->steps);
		if (ago == 0)
			s->hours[hour] = plus(s->hours[hour], b->steps);
	}
}

uint8_t steps_weekday(const struct steps_sums *s, size_t i)
{
	return wm_history_weekday(s->today - (STEPS_DAYS - 1) + (int32_t)i);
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
