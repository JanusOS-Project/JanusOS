// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: quarters of an hour of heart rates as the lowest and the highest of each hour of today,
 * and the limits of the charts (wm/heart/rates.c), by tables. A bucket is given by the local time
 * it was measured at and the offset of that time, as the service has it.
 */
#include "harness.h"

#include "heart/rates.h"

#include <string.h>

/* 2026-12-23, a Wednesday, and the day on which Central Europe sets its clocks back */
#define TODAY  20810
#define AUTUMN 20751

#define MOST_BUCKETS 5

/* A moment, by the clock on the wall */
#define AT(day, hour, minute, offset) \
	((uint32_t)((day) * 86400 + (hour) * 3600 + (minute) * 60 - (offset) * 60))
/* The bucket that begins at it */
#define BUCKET(day, hour, minute, offset, low_, high_) \
	{ .start = AT(day, hour, minute, offset),      \
	  .utc_offset_min = (offset),                  \
	  .count = 1,                                  \
	  .low = (low_),                               \
	  .high = (high_) }

static const struct {
	const char *name;
	uint32_t now;
	int offset;
	struct dc_health_hr_bucket buckets[MOST_BUCKETS];
	/* The hours with a reading, in order */
	struct {
		uint8_t hour, low, high;
	} hours[MOST_BUCKETS];
} cases[] = {
	{ .name = "the lowest and the highest of an hour, in any order",
	  .now = AT(TODAY, 9, 50, 480),
	  .offset = 480,
	  .buckets = { BUCKET(TODAY, 9, 0, 480, 61, 90), BUCKET(TODAY, 9, 15, 480, 58, 64),
		       BUCKET(TODAY, 9, 30, 480, 70, 124), BUCKET(TODAY, 9, 45, 480, 66, 66) },
	  .hours = { { 9, 58, 124 } } },
	{ .name = "one reading in an hour",
	  .now = AT(TODAY, 9, 50, 480),
	  .offset = 480,
	  .buckets = { BUCKET(TODAY, 3, 15, 480, 49, 49) },
	  .hours = { { 3, 49, 49 } } },
	{ .name = "just after midnight",
	  .now = AT(TODAY, 0, 0, 480),
	  .offset = 480,
	  .buckets = { BUCKET(TODAY - 1, 0, 0, 480, 40, 41), BUCKET(TODAY - 1, 23, 45, 480, 50, 52),
		       BUCKET(TODAY, 0, 0, 480, 54, 55) },
	  .hours = { { 0, 54, 55 } } },
	/* The hours are those of each place, though the buckets are 9 hours apart, not 2 */
	{ .name = "a flight to the west between two buckets",
	  .now = AT(TODAY, 10, 20, 60),
	  .offset = 60,
	  .buckets = { BUCKET(TODAY, 8, 0, 480, 60, 70), BUCKET(TODAY, 10, 0, 60, 80, 90) },
	  .hours = { { 8, 60, 70 }, { 10, 80, 90 } } },
	/* The evening before, as it was there, is still today here; tomorrow there is not */
	{ .name = "a flight over the date line",
	  .now = AT(TODAY, 9, 30, -480),
	  .offset = -480,
	  .buckets = { BUCKET(TODAY, 23, 0, 480, 60, 61), BUCKET(TODAY + 1, 1, 0, 480, 62, 63),
		       BUCKET(TODAY, 9, 15, -480, 64, 65) },
	  .hours = { { 9, 64, 65 }, { 23, 60, 61 } } },
	{ .name = "an hour there twice in autumn",
	  .now = AT(AUTUMN, 3, 30, 60),
	  .offset = 60,
	  .buckets = { BUCKET(AUTUMN, 2, 15, 120, 50, 60), BUCKET(AUTUMN, 2, 15, 60, 48, 52) },
	  .hours = { { 2, 48, 60 } } },
	{ .name = "the clock never set, in the west", .now = 0, .offset = -300 },
};

static void check(size_t i)
{
	struct heart_hours h;
	uint8_t low[HISTORY_HOURS] = { 0 }, high[HISTORY_HOURS] = { 0 };
	size_t count = 0;

	while (count < MOST_BUCKETS && cases[i].buckets[count].count)
		count++;
	for (size_t k = 0; k < MOST_BUCKETS && cases[i].hours[k].low; k++) {
		low[cases[i].hours[k].hour] = cases[i].hours[k].low;
		high[cases[i].hours[k].hour] = cases[i].hours[k].high;
	}
	heart_hours_begin(&h, cases[i].now, cases[i].offset);
	/* A page at a time comes to the same */
	heart_hours_add(&h, cases[i].buckets, count / 2);
	heart_hours_add(&h, cases[i].buckets + count / 2, count - count / 2);
	CHECK(!memcmp(h.low, low, sizeof(low)));
	CHECK(!memcmp(h.high, high, sizeof(high)));
}

/* Round limits, the middle one in the middle, and nothing outside of them */
static void axes(void)
{
	static const struct {
		struct heart_range range;
		struct heart_axis axis;
	} known[] = {
		{ { 0, 0 }, { 50, 100, 150 } },	   { { 50, 142 }, { 40, 100, 160 } },
		{ { 58, 124 }, { 50, 90, 130 } },  { { 72, 72 }, { 60, 70, 80 } },
		{ { 55, 61 }, { 50, 60, 70 } },	   { { 60, 60 }, { 50, 60, 70 } },
		{ { 30, 220 }, { 20, 120, 220 } },
	};

	for (size_t i = 0; i < DC_ARRAY_SIZE(known); i++) {
		struct heart_axis a = heart_axis(known[i].range);

		CHECK_EQ(a.bottom, known[i].axis.bottom);
		CHECK_EQ(a.middle, known[i].axis.middle);
		CHECK_EQ(a.top, known[i].axis.top);
	}
	for (unsigned low = 1; low <= UINT8_MAX; low++) {
		for (unsigned high = low; high <= UINT8_MAX; high++) {
			struct heart_range r = { (uint8_t)low, (uint8_t)high };
			struct heart_axis a = heart_axis(r);
			bool round = !(a.bottom % 10) && !(a.middle % 10) && !(a.top % 10);

			if (round && a.bottom < low && a.top >= high &&
			    a.top - a.middle == a.middle - a.bottom && heart_entry(&a, r.low) &&
			    heart_entry(&a, r.high) <= a.top - a.bottom)
				continue;
			printf("  FAIL: %u to %u on %u, %u, %u\n", low, high, a.bottom, a.middle,
			       a.top);
			test_failures++;
			return;
		}
	}
}

void test_rates(void)
{
	static const uint8_t lows[] = { 0, 61, 0, 48, 72 }, highs[] = { 0, 124, 0, 50, 72 };
	struct heart_range r;

	for (size_t i = 0; i < DC_ARRAY_SIZE(cases); i++) {
		int before = test_failures;

		check(i);
		if (test_failures != before)
			printf("  in: %s\n", cases[i].name);
	}

	r = heart_range(lows, highs, DC_ARRAY_SIZE(lows));
	CHECK(r.low == 48 && r.high == 124);
	r = heart_range(lows, highs, 1);
	CHECK(!r.low && !r.high);
	axes();
	CHECK_EQ(heart_entry(&(struct heart_axis){ 50, 100, 150 }, 72), 22);
	/* A gap in the series, not a column at the foot */
	CHECK_EQ(heart_entry(&(struct heart_axis){ 50, 100, 150 }, 0), 0);
}
