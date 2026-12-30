// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The buckets of the activity history (services/health/history.c), called directly: what is counted
 * where, what a clock that is set does to them, the days they belong to, and their stored form.
 * test_activity.c has them behind the clock, the sensor and the flash.
 */
#include "harness.h"

#include "health/history.h"

#include <string.h>

/* 2026-01-05 10:00 UTC, the start of a bucket */
#define T_10H 1767607200u
#define HOUR  3600u
#define DAY   86400u

static struct history h;

static void clear(void)
{
	memset(&h, 0, sizeof(h));
}

static void check_bucket(size_t i, uint32_t start, uint32_t steps, int offset_min)
{
	const struct history_bucket *b = history_at(&h, i);

	CHECK_EQ(b->start, start);
	CHECK_EQ(b->steps, steps);
	CHECK_EQ(b->offset_min, offset_min);
}

static size_t left_from(uint32_t from)
{
	size_t left;

	history_find(&h, from, &left);
	return left;
}

/* What is counted in a quarter of an hour is one bucket, and a quiet quarter none */
void test_history_count(void)
{
	clear();
	history_add(&h, T_10H + 1, 480, 10, false);
	history_add(&h, T_10H + 899, 480, 5, false);
	history_add(&h, T_10H + 900, -210, 7, false);
	history_add(&h, T_10H + 1000, 480, 0, false);
	history_add(&h, T_10H + HOUR, 840, 1, false);
	CHECK_EQ(h.count, 3);
	check_bucket(0, T_10H, 15, 480);
	check_bucket(1, T_10H + 900, 7, -210);
	check_bucket(2, T_10H + HOUR, 1, 840);
	CHECK_EQ(history_last(&h), T_10H + HOUR);
	CHECK_EQ(left_from(0), 3);
	CHECK_EQ(left_from(T_10H + 1), 2);
	CHECK_EQ(left_from(T_10H + 900), 2);
	CHECK_EQ(left_from(T_10H + HOUR), 1);
	CHECK_EQ(left_from(T_10H + HOUR + 1), 0);

	/* A clock that goes back without a word: the steps are kept where time ended */
	history_add(&h, T_10H, 0, 2, false);
	CHECK_EQ(h.count, 3);
	check_bucket(2, T_10H + HOUR, 3, 840);

	/* A bucket is full before it counts from 0 again */
	history_add(&h, T_10H + 2 * HOUR, 0, UINT32_MAX, false);
	history_add(&h, T_10H + 2 * HOUR, 0, UINT32_MAX, false);
	check_bucket(3, T_10H + 2 * HOUR, HISTORY_STEPS_MAX, 0);
}

/* The oldest go when there is no room; every quarter of an hour of the promised days fits */
void test_history_full(void)
{
	clear();
	CHECK(HISTORY_MAX >= 7 * 96);
	for (uint32_t i = 0; i < HISTORY_MAX + 100u; i++)
		history_add(&h, T_10H + i * 900, 0, i + 1, false);
	CHECK_EQ(h.count, HISTORY_MAX);
	check_bucket(0, T_10H + 100 * 900, 101, 0);
	check_bucket(HISTORY_MAX - 1, T_10H + (HISTORY_MAX + 99u) * 900, HISTORY_MAX + 100, 0);
	CHECK_EQ(left_from(T_10H + 200 * 900), HISTORY_MAX - 100);
}

/* Steps taken back go from the day's last buckets, and from no other day's */
void test_history_lower(void)
{
	const int32_t day = history_day(T_10H, 0);
	struct history_block b;
	uint8_t buf[HISTORY_BLOCK_SIZE(8)];

	clear();
	history_add(&h, T_10H - DAY, 0, 50, false);
	history_add(&h, T_10H, 0, 10, false);
	history_add(&h, T_10H + 900, 0, 20, false);
	history_add(&h, T_10H + 1800, 0, 30, false);
	history_add(&h, T_10H + DAY, 0, 70, false);
	(void)history_export(&h, &(struct history_block){ .id = 1 }, buf, sizeof(buf));
	CHECK(!h.changed);
	history_lower(&h, day, 0);
	CHECK(!h.changed);
	history_lower(&h, day, 35);
	CHECK_EQ(h.count, 4);
	check_bucket(0, T_10H - DAY, 50, 0);
	check_bucket(1, T_10H, 10, 0);
	check_bucket(2, T_10H + 900, 15, 0);
	check_bucket(3, T_10H + DAY, 70, 0);
	/* What is stored next takes the bucket that went away with it */
	CHECK(h.changed);
	CHECK_EQ(h.changed_from, T_10H + 900);
	(void)history_export(&h, &(struct history_block){ .id = 1 }, buf, sizeof(buf));
	clear();
	history_add(&h, T_10H + 1800, 0, 30, false);
	CHECK_EQ(history_import(&h, buf, HISTORY_BLOCK_SIZE(2), &b), 0);
	CHECK_EQ(h.count, 2);
	check_bucket(0, T_10H + 900, 15, 0);

	/* More than the day has: all of it, and no more; the loose ones as well */
	clear();
	history_add(&h, T_10H - DAY, 0, 50, false);
	history_add(&h, 100, 0, 5, true);
	history_add(&h, 1000, 0, 6, true);
	history_lower(&h, 0, 1000);
	CHECK_EQ(h.count, 1);
	CHECK_EQ(h.loose, 0);
	check_bucket(0, T_10H - DAY, 50, 0);
}

/* The clock set by somebody, when it was right as far as anybody knew */
void test_history_set(void)
{
	/* Forward: nothing changes, and there is a gap */
	clear();
	history_add(&h, T_10H, 0, 10, false);
	history_set(&h, T_10H + HOUR, 0, HOUR);
	history_add(&h, T_10H + HOUR, 0, 5, false);
	CHECK_EQ(h.count, 2);

	/* Back by an hour and a half: what would be in the future is gone, with its steps */
	history_add(&h, T_10H + 2 * HOUR, 0, 7, false);
	h.changed = false;
	history_set(&h, T_10H + HOUR / 2, 0, -(int64_t)(HOUR * 3 / 2));
	CHECK_EQ(h.count, 1);
	check_bucket(0, T_10H, 10, 0);
	CHECK(h.changed);
	CHECK_EQ(h.changed_from, T_10H + HOUR / 2 + 900);

	/* Corrected by two seconds, over the start of a bucket: its steps stay in the day */
	history_add(&h, T_10H + HOUR + 1, 60, 3, false);
	history_set(&h, T_10H + HOUR - 1, 60, -2);
	CHECK_EQ(h.count, 2);
	check_bucket(1, T_10H + HOUR - 900, 3, 60);
	/* And within one, nothing happens */
	history_set(&h, T_10H + HOUR - 100, 60, -99);
	CHECK_EQ(h.count, 2);
	check_bucket(1, T_10H + HOUR - 900, 3, 60);
	/* All the way back: empty */
	history_set(&h, 1000, 60, -(int64_t)T_10H);
	CHECK_EQ(h.count, 0);
	CHECK_EQ(history_last(&h), 0);
}

/* What was counted before anybody set the clock is moved to when it was */
void test_history_loose(void)
{
	/* 40 days, a quarter of an hour and 100 s behind */
	const int64_t jump = 40 * DAY + 1000;
	const uint32_t real = T_10H + 40 * DAY;

	clear();
	history_add(&h, T_10H + 60, 0, 10, true);
	history_add(&h, T_10H + 900, 0, 20, true);
	history_add(&h, T_10H + 2700 + 10, 0, 30, true);
	CHECK_EQ(h.loose, 3);
	/* Neither to be stored, nor given out, nor the latest one of what is */
	CHECK(!h.changed);
	CHECK_EQ(left_from(0), 0);
	CHECK_EQ(history_last(&h), 0);
	history_set(&h, T_10H + 2700 + 20 + (uint32_t)jump, 480, jump);
	CHECK_EQ(h.loose, 0);
	CHECK_EQ(h.count, 3);
	check_bucket(0, real + 900, 10, 480);
	check_bucket(1, real + 1800, 20, 480);
	/* The last one by its last steps, at 2710 + 1000 */
	check_bucket(2, real + 3600, 30, 480);
	CHECK(h.changed);
	CHECK_EQ(h.changed_from, real + 900);

	/* A battery that was empty: the clock starts far behind what is stored, and is set */
	clear();
	history_add(&h, T_10H + 30 * DAY, 0, 100, false);
	history_add(&h, T_10H + 31 * DAY, 0, 200, false);
	history_add(&h, T_10H + 5, 0, 3, true);
	history_add(&h, T_10H + 6, 0, 4, true);
	CHECK_EQ(h.count, 3);
	CHECK_EQ(left_from(0), 2);
	CHECK_EQ(history_last(&h), T_10H + 31 * DAY);
	history_set(&h, T_10H + 32 * DAY + 10, 0, 32 * DAY);
	CHECK_EQ(h.count, 3);
	check_bucket(1, T_10H + 31 * DAY, 200, 0);
	check_bucket(2, T_10H + 32 * DAY, 7, 0);

	/*
	 * The same, but to a time before the end of what is stored: that end goes, the steps stay
	 */
	clear();
	history_add(&h, T_10H + 30 * DAY, 0, 100, false);
	history_add(&h, T_10H + 31 * DAY, 0, 200, false);
	history_add(&h, T_10H + 5, 0, 3, true);
	history_set(&h, T_10H + 30 * DAY + 10, 0, 30 * DAY);
	CHECK_EQ(h.count, 1);
	check_bucket(0, T_10H + 30 * DAY, 103, 0);

	/* More of them than there is room for */
	clear();
	history_add(&h, T_10H, 0, 1, false);
	for (uint32_t i = 0; i < HISTORY_MAX + 3u; i++)
		history_add(&h, T_10H + i * 900, 0, 1, true);
	CHECK_EQ(h.count, HISTORY_MAX);
	CHECK_EQ(h.loose, HISTORY_MAX);
	history_set(&h, T_10H + 100 * DAY, 0, 0);
	CHECK_EQ(h.count, HISTORY_MAX);
}

/* A bucket belongs to the day the watch showed as it counted */
void test_history_days(void)
{
	/* 2026-10-25 00:00 in London, which that day ends summer time: 23:00 UTC the day before */
	const uint32_t autumn = 1792882800u;
	int32_t day;

	CHECK_EQ(history_day(0, 0), 0);
	CHECK_EQ(history_day(0, -1), -1);
	CHECK_EQ(history_day(DAY - 1, 0), 0);
	CHECK_EQ(history_day(DAY, -60), 0);
	CHECK_EQ(history_day(0, -24 * 60), -1);
	CHECK_EQ(history_day(T_10H, 14 * 60), history_day(T_10H, 0) + 1);

	/* Midnight in Shanghai is at 16:00 UTC */
	clear();
	history_add(&h, T_10H + 6 * HOUR - 1, 480, 10, false);
	history_add(&h, T_10H + 6 * HOUR, 480, 20, false);
	day = history_day(T_10H, 480);
	CHECK_EQ(history_total(&h, day), 10);
	CHECK_EQ(history_total(&h, day + 1), 20);
	CHECK_EQ(history_total(&h, day + 2), 0);

	/* A flight to New York: the evening there is the same day again, and what was already
	 * counted on the next one stays there */
	history_add(&h, T_10H + 7 * HOUR, -300, 40, false);
	CHECK_EQ(history_total(&h, day), 50);
	CHECK_EQ(history_total(&h, day + 1), 20);

	/* A day of 25 hours, a step in each quarter of them */
	clear();
	for (uint32_t t = autumn - 900; t < autumn + 26 * HOUR; t += 900)
		history_add(&h, t, t < 1792890000u ? 60 : 0, 1, false);
	CHECK_EQ(history_total(&h, history_day(autumn, 60)), 25 * 4);
}

static uint8_t buf[HISTORY_BLOCK_SIZE(HISTORY_MAX)];

/* What is stored comes back, and each block only says what has changed */
void test_history_blocks(void)
{
	struct history_block b = { .id = 77, .counter = 1234 }, back = { 0 };
	static uint8_t first[HISTORY_BLOCK_SIZE(4)], second[HISTORY_BLOCK_SIZE(4)];
	static uint8_t third[HISTORY_BLOCK_SIZE(4)];
	size_t n1, n2, n3;

	clear();
	CHECK_EQ(history_export(&h, &b, buf, HISTORY_BLOCK_SIZE(1) - 1), 0);
	CHECK_EQ(history_export(&h, &b, buf, sizeof(buf)), HISTORY_BLOCK_SIZE(0));

	history_add(&h, T_10H, 480, 11, false);
	history_add(&h, T_10H + 900, -210, 22, false);
	n1 = history_export(&h, &b, first, sizeof(first));
	CHECK_EQ(n1, HISTORY_BLOCK_SIZE(2));
	CHECK(!h.changed);
	/* The bucket goes on counting, and there is one more */
	history_add(&h, T_10H + 901, -210, 3, false);
	history_add(&h, T_10H + 1800, -210, 44, false);
	b.counter = 5678;
	n2 = history_export(&h, &b, second, sizeof(second));
	CHECK_EQ(n2, HISTORY_BLOCK_SIZE(2));
	/* The clock goes back: nothing is left to say but that */
	history_set(&h, T_10H + 1799, -210, -4000);
	CHECK(h.changed);
	b.unset = true;
	n3 = history_export(&h, &b, third, sizeof(third));
	CHECK_EQ(n3, HISTORY_BLOCK_SIZE(0));

	clear();
	CHECK_EQ(history_import(&h, first, n1, &back), 0);
	CHECK(back.id == 77 && back.counter == 1234 && !back.unset);
	check_bucket(0, T_10H, 11, 480);
	check_bucket(1, T_10H + 900, 22, -210);
	CHECK_EQ(history_import(&h, second, n2, &back), 0);
	CHECK_EQ(back.counter, 5678);
	CHECK_EQ(h.count, 3);
	check_bucket(1, T_10H + 900, 25, -210);
	check_bucket(2, T_10H + 1800, 44, -210);
	CHECK_EQ(history_import(&h, third, n3, &back), 0);
	CHECK(back.unset);
	CHECK_EQ(h.count, 2);
	CHECK(!h.changed);

	/* What does not fit one block is in the next ones */
	clear();
	for (uint32_t i = 0; i < 10; i++)
		history_add(&h, T_10H + i * 900, 0, i + 1, false);
	n1 = history_export(&h, &b, first, sizeof(first));
	CHECK_EQ(n1, HISTORY_BLOCK_SIZE(4));
	CHECK(h.changed);
	CHECK_EQ(h.changed_from, T_10H + 4 * 900);
	/* One that was not stored is written again, with what follows */
	n2 = history_export(&h, &b, second, sizeof(second));
	history_export_failed(&h, second);
	CHECK_EQ(h.changed_from, T_10H + 4 * 900);
	n2 = history_export(&h, &b, second, sizeof(second));
	n3 = history_export(&h, &b, third, sizeof(third));
	CHECK_EQ(n3, HISTORY_BLOCK_SIZE(2));
	CHECK(!h.changed);
	clear();
	CHECK_EQ(history_import(&h, first, n1, &back), 0);
	CHECK_EQ(history_import(&h, second, n2, &back), 0);
	CHECK_EQ(history_import(&h, third, n3, &back), 0);
	CHECK_EQ(h.count, 10);
	check_bucket(9, T_10H + 9 * 900, 10, 0);
}

/* A block that is not one changes nothing */
void test_history_bad_blocks(void)
{
	struct history_block b = { .id = 1 }, back = { .id = 5 };
	uint32_t word;
	size_t n;

	clear();
	history_add(&h, T_10H, 0, 1, false);
	history_add(&h, T_10H + 900, 0, 2, false);
	n = history_export(&h, &b, buf, sizeof(buf));
	for (size_t len = 0; len < n; len++)
		CHECK_EQ(history_import(&h, buf, len, &back), -1);
	CHECK_EQ(history_import(&h, buf, n + 1, &back), -1);
	/* Its second bucket not after the first, not on a quarter, and before what it is about */
	memcpy(&word, buf + HISTORY_BLOCK_SIZE(1), sizeof(word));
	for (int i = 0; i < 3; i++) {
		static const uint32_t bad[] = { T_10H, T_10H + 901, T_10H - 900 };

		memcpy(buf + HISTORY_BLOCK_SIZE(1), &bad[i], sizeof(word));
		CHECK_EQ(history_import(&h, buf, n, &back), -1);
	}
	memcpy(buf + HISTORY_BLOCK_SIZE(1), &word, sizeof(word));
	/* Another version */
	buf[0]++;
	CHECK_EQ(history_import(&h, buf, n, &back), -1);
	buf[0]--;
	CHECK_EQ(back.id, 5);
	CHECK_EQ(h.count, 2);
	CHECK_EQ(history_import(&h, buf, n, &back), 0);
	CHECK_EQ(h.count, 2);
	CHECK_EQ(back.id, 1);
}
