// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: quarters of an hour of steps added up to the hours of today and the last seven days
 * (wm/steps/buckets.c), by tables. A bucket is given by the local time it was counted at and the
 * offset of that time, as the service has it.
 */
#include "harness.h"

#include "history/history.h"
#include "steps/buckets.h"

#include <string.h>

/* 2026-12-23, a Wednesday, and the two days on which Central Europe changes its clocks */
#define TODAY  20810
#define SPRING 20541
#define AUTUMN 20751

#define MOST_BUCKETS 6

/* A moment, by the clock on the wall */
#define AT(day, hour, minute, offset) \
	((uint32_t)((day) * 86400 + (hour) * 3600 + (minute) * 60 - (offset) * 60))
/* The bucket that begins at it */
#define BUCKET(day, hour, minute, offset, steps_) \
	{ .start = AT(day, hour, minute, offset), .steps = (steps_), .utc_offset_min = (offset) }

static const struct {
	const char *name;
	uint32_t now;
	int offset;
	struct dc_health_bucket buckets[MOST_BUCKETS];
	/* The hours that are not 0, in order, and the days */
	struct {
		uint8_t hour;
		uint32_t steps;
	} hours[MOST_BUCKETS];
	uint32_t days[STEPS_DAYS];
	uint32_t mean;
	int best;
} cases[] = {
	{ .name = "just before midnight",
	  .now = AT(TODAY - 1, 23, 59, 480),
	  .offset = 480,
	  .buckets = { BUCKET(TODAY - 1, 0, 0, 480, 7), BUCKET(TODAY - 1, 23, 45, 480, 100) },
	  .hours = { { 0, 7 }, { 23, 100 } },
	  .days = { 0, 0, 0, 0, 0, 0, 107 },
	  .mean = 107,
	  .best = 23 },
	{ .name = "just after midnight",
	  .now = AT(TODAY, 0, 0, 480),
	  .offset = 480,
	  .buckets = { BUCKET(TODAY - 1, 0, 0, 480, 7), BUCKET(TODAY - 1, 23, 45, 480, 100),
		       BUCKET(TODAY, 0, 0, 480, 30) },
	  .hours = { { 0, 30 } },
	  .days = { 0, 0, 0, 0, 0, 107, 30 },
	  .mean = 69,
	  .best = 0 },
	/* The hours are those of each place, though the buckets are 9 hours apart, not 2 */
	{ .name = "a flight to the west between two buckets",
	  .now = AT(TODAY, 10, 20, 60),
	  .offset = 60,
	  .buckets = { BUCKET(TODAY, 8, 0, 480, 200), BUCKET(TODAY, 10, 0, 60, 300) },
	  .hours = { { 8, 200 }, { 10, 300 } },
	  .days = { 0, 0, 0, 0, 0, 0, 500 },
	  .mean = 500,
	  .best = 10 },
	/* The evening before, as it was there, is still today here, and what was already tomorrow
	 * there waits for it */
	{ .name = "a flight over the date line",
	  .now = AT(TODAY, 9, 30, -480),
	  .offset = -480,
	  .buckets = { BUCKET(TODAY, 23, 0, 480, 40), BUCKET(TODAY + 1, 1, 0, 480, 50),
		       BUCKET(TODAY, 9, 15, -480, 60) },
	  .hours = { { 9, 60 }, { 23, 40 } },
	  .days = { 0, 0, 0, 0, 0, 0, 100 },
	  .mean = 100,
	  .best = 9 },
	{ .name = "an hour left out in spring",
	  .now = AT(SPRING, 3, 30, 120),
	  .offset = 120,
	  .buckets = { BUCKET(SPRING, 1, 45, 60, 10), BUCKET(SPRING, 3, 0, 120, 20) },
	  .hours = { { 1, 10 }, { 3, 20 } },
	  .days = { 0, 0, 0, 0, 0, 0, 30 },
	  .mean = 30,
	  .best = 3 },
	{ .name = "an hour there twice in autumn",
	  .now = AT(AUTUMN, 3, 30, 60),
	  .offset = 60,
	  .buckets = { BUCKET(AUTUMN, 1, 45, 120, 12), BUCKET(AUTUMN, 2, 15, 120, 10),
		       BUCKET(AUTUMN, 2, 15, 60, 7), BUCKET(AUTUMN, 3, 0, 60, 5) },
	  .hours = { { 1, 12 }, { 2, 17 }, { 3, 5 } },
	  .days = { 0, 0, 0, 0, 0, 0, 34 },
	  .mean = 34,
	  .best = 2 },
	/* The days before are 0, and not in the mean; two days without a step since are in it */
	{ .name = "a history that begins in this week",
	  .now = AT(TODAY, 12, 0, 0),
	  .buckets = { BUCKET(TODAY - 3, 12, 0, 0, 1000), BUCKET(TODAY, 9, 0, 0, 501) },
	  .hours = { { 9, 501 } },
	  .days = { 0, 0, 0, 1000, 0, 0, 501 },
	  .mean = 375,
	  .best = 9 },
	{ .name = "no step today yet",
	  .now = AT(TODAY, 6, 0, 0),
	  .buckets = { BUCKET(TODAY - 1, 12, 0, 0, 1000) },
	  .days = { 0, 0, 0, 0, 0, 1000, 0 },
	  .mean = 500,
	  .best = -1 },
	/* The seven days whole, also far in the east, whose days begin first, and none more */
	{ .name = "the first of the days",
	  .now = AT(TODAY, 12, 0, 840),
	  .offset = 840,
	  .buckets = { BUCKET(TODAY - 7, 23, 45, 840, 5), BUCKET(TODAY - 6, 0, 0, 840, 6),
		       BUCKET(TODAY - 6, 23, 45, -720, 8) },
	  .days = { 14, 0, 0, 0, 0, 0, 0 },
	  .mean = 2,
	  .best = -1 },
	/* A clock that nobody has set is at the epoch, and west of Greenwich before it */
	{ .name = "the clock never set", .now = 0, .best = -1 },
	{ .name = "the clock never set, in the west", .now = 0, .offset = -300, .best = -1 },
	{ .name = "more than a number holds",
	  .now = AT(TODAY, 12, 0, 0),
	  .buckets = { BUCKET(TODAY, 9, 0, 0, UINT32_MAX), BUCKET(TODAY, 9, 15, 0, 9) },
	  .hours = { { 9, UINT32_MAX } },
	  .days = { 0, 0, 0, 0, 0, 0, UINT32_MAX },
	  .mean = UINT32_MAX,
	  .best = 9 },
};

static void check(size_t i)
{
	struct steps_sums s, apart;
	uint32_t hours[STEPS_HOURS] = { 0 }, from;
	size_t count = 0;

	while (count < MOST_BUCKETS && cases[i].buckets[count].steps)
		count++;
	for (size_t k = 0; k < MOST_BUCKETS && cases[i].hours[k].steps; k++)
		hours[cases[i].hours[k].hour] = cases[i].hours[k].steps;
	steps_sums_begin(&s, cases[i].now, cases[i].offset);
	steps_sums_add(&s, cases[i].buckets, count);
	CHECK(!memcmp(s.hours, hours, sizeof(hours)));
	CHECK(!memcmp(s.days, cases[i].days, sizeof(s.days)));
	CHECK_EQ(steps_mean(&s), cases[i].mean);
	CHECK_EQ(steps_best_hour(&s), cases[i].best);

	/* A page at a time comes to the same, and only what is asked for comes: from there on */
	steps_sums_begin(&apart, cases[i].now, cases[i].offset);
	from = steps_sums_from(&apart);
	for (size_t k = 0; k < count; k++)
		if (cases[i].buckets[k].start >= from)
			steps_sums_add(&apart, &cases[i].buckets[k], 1);
	CHECK(!memcmp(&apart, &s, sizeof(s)));
}

void test_buckets(void)
{
	static const uint32_t scales[][2] = {
		{ 0, 1000 },	  { 999, 1000 },     { 1000, 1000 },   { 1001, 2000 },
		{ 2010, 3000 },	  { 8001, 10000 },   { 10001, 20000 }, { 60000, 60000 },
		{ 60001, 60000 }, { 280000, 60000 },
	};
	static const struct {
		uint32_t date;
		uint8_t weekday;
	} dates[] = {
		{ 19700101, 4 }, { 20000229, 2 }, { 20240229, 4 }, { 20240301, 5 },
		{ 20251231, 3 }, { 20260228, 6 }, { 20260301, 0 }, { 20270101, 5 },
		{ 21000228, 0 }, { 21000301, 1 }, { 0, 0 },	   { 20261301, 0 },
	};
	struct steps_sums s;

	for (size_t i = 0; i < DC_ARRAY_SIZE(cases); i++) {
		int before = test_failures;

		check(i);
		if (test_failures != before)
			printf("  in: %s\n", cases[i].name);
	}

	/* Thursday to Wednesday */
	steps_sums_begin(&s, AT(TODAY, 0, 0, 480), 480);
	for (size_t i = 0; i < STEPS_DAYS; i++)
		CHECK_EQ(steps_weekday(&s, i), (4 + i) % 7);
	/* 1969-12-25 was a Thursday, too */
	steps_sums_begin(&s, 0, -300);
	CHECK_EQ(steps_weekday(&s, 0), 4);
	CHECK_EQ(steps_weekday(&s, 6), 3);
	for (size_t i = 0; i < DC_ARRAY_SIZE(dates); i++)
		CHECK_EQ(wm_history_date_weekday(dates[i].date), dates[i].weekday);

	for (size_t i = 0; i < DC_ARRAY_SIZE(scales); i++)
		CHECK_EQ(steps_scale(scales[i][0]), scales[i][1]);
}
