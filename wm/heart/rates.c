// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate by the hour and the limits of its charts, see rates.h.
 */

#include "rates.h"

#include <string.h>

void heart_hours_begin(struct heart_hours *h, uint32_t now, int offset_min)
{
	memset(h, 0, sizeof(*h));
	h->today = wm_history_day(now, offset_min, NULL);
}

/* One more rate: into the lowest or the highest so far, of which 0 is none */
static void take(uint8_t *low, uint8_t *high, uint8_t lower, uint8_t higher)
{
	if (lower && (!*low || lower < *low))
		*low = lower;
	if (higher > *high)
		*high = higher;
}

void heart_hours_add(struct heart_hours *h, const struct dc_health_hr_bucket *buckets, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		const struct dc_health_hr_bucket *b = &buckets[i];
		uint8_t hour;

		if (wm_history_day(b->start, b->utc_offset_min, &hour) == h->today)
			take(&h->low[hour], &h->high[hour], b->low, b->high);
	}
}

struct heart_range heart_range(const uint8_t *lows, const uint8_t *highs, size_t count)
{
	struct heart_range range = { 0 };

	for (size_t i = 0; i < count; i++)
		take(&range.low, &range.high, lows[i], highs[i]);
	return range;
}

struct heart_axis heart_axis(struct heart_range range)
{
	struct heart_axis axis = { 50, 100, 150 };
	unsigned bottom, half;

	if (!range.low)
		return axis;
	/* Tens, as many of them above the middle as below it, and some room under the lowest */
	bottom = range.low > 5 ? (range.low - 5u) / 10 * 10 : 0;
	half = (range.high - bottom + 19) / 20 * 10;
	axis.bottom = (uint16_t)bottom;
	axis.middle = (uint16_t)(bottom + half);
	axis.top = (uint16_t)(bottom + 2 * half);
	return axis;
}

uint16_t heart_entry(const struct heart_axis *axis, uint8_t rate)
{
	return rate > axis->bottom ? (uint16_t)(rate - axis->bottom) : 0;
}
