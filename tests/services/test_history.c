// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The buckets of the activity history (services/health/history.c), called directly: what is counted
 * where, what a clock that is set does to them, the days they belong to, and their stored form;
 * of steps, and then of heart rates, for which the same rules hold.
 * test_activity.c has them behind the clock, the sensor and the flash, and so has test_heart.c.
 */
#include "harness.h"

#include "health/history.h"

#include <string.h>

/* 2026-01-05 10:00 UTC, the start of a bucket */
#define T_10H 1767607200u
#define HOUR  3600u
#define DAY   86400u

static struct history h;
/* Of the heart rates */
static struct history hr;

static void clear(void)
{
	static struct history_bucket ring[HISTORY_MAX];
	static struct history_rate_bucket rates[HISTORY_MAX];

	history_begin(&h, &history_of_steps, ring);
	history_begin(&hr, &history_of_rates, rates);
}

static void check_bucket(size_t i, uint32_t start, uint32_t steps, int offset_min)
{
	const struct history_bucket *b = history_at(&h, i);

	CHECK_EQ(b->start, start);
	CHECK_EQ(b->value, steps);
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
	(void)history_export(&h, NULL, &(struct history_block){ .id = 1 }, buf, sizeof(buf));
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
	(void)history_export(&h, NULL, &(struct history_block){ .id = 1 }, buf, sizeof(buf));
	clear();
	history_add(&h, T_10H + 1800, 0, 30, false);
	CHECK_EQ(history_import(&h, NULL, buf, HISTORY_BLOCK_SIZE(2), &b), 0);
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
	CHECK_EQ(history_export(&h, NULL, &b, buf, HISTORY_BLOCK_SIZE(1) - 1), 0);
	CHECK_EQ(history_export(&h, NULL, &b, buf, sizeof(buf)), HISTORY_BLOCK_SIZE(0));

	history_add(&h, T_10H, 480, 11, false);
	history_add(&h, T_10H + 900, -210, 22, false);
	n1 = history_export(&h, NULL, &b, first, sizeof(first));
	CHECK_EQ(n1, HISTORY_BLOCK_SIZE(2));
	CHECK(!h.changed);
	/* The bucket goes on counting, and there is one more */
	history_add(&h, T_10H + 901, -210, 3, false);
	history_add(&h, T_10H + 1800, -210, 44, false);
	b.counter = 5678;
	n2 = history_export(&h, NULL, &b, second, sizeof(second));
	CHECK_EQ(n2, HISTORY_BLOCK_SIZE(2));
	/* The clock goes back: nothing is left to say but that */
	history_set(&h, T_10H + 1799, -210, -4000);
	CHECK(h.changed);
	b.unset = true;
	n3 = history_export(&h, NULL, &b, third, sizeof(third));
	CHECK_EQ(n3, HISTORY_BLOCK_SIZE(0));

	clear();
	CHECK_EQ(history_import(&h, NULL, first, n1, &back), 0);
	CHECK(back.id == 77 && back.counter == 1234 && !back.unset);
	check_bucket(0, T_10H, 11, 480);
	check_bucket(1, T_10H + 900, 22, -210);
	CHECK_EQ(history_import(&h, NULL, second, n2, &back), 0);
	CHECK_EQ(back.counter, 5678);
	CHECK_EQ(h.count, 3);
	check_bucket(1, T_10H + 900, 25, -210);
	check_bucket(2, T_10H + 1800, 44, -210);
	CHECK_EQ(history_import(&h, NULL, third, n3, &back), 0);
	CHECK(back.unset);
	CHECK_EQ(h.count, 2);
	CHECK(!h.changed);

	/* What does not fit one block is in the next ones */
	clear();
	for (uint32_t i = 0; i < 10; i++)
		history_add(&h, T_10H + i * 900, 0, i + 1, false);
	n1 = history_export(&h, NULL, &b, first, sizeof(first));
	CHECK_EQ(n1, HISTORY_BLOCK_SIZE(4));
	CHECK(h.changed);
	CHECK_EQ(h.changed_from, T_10H + 4 * 900);
	/* One that was not stored is written again, with what follows */
	n2 = history_export(&h, NULL, &b, second, sizeof(second));
	history_export_failed(&h, NULL, second);
	CHECK_EQ(h.changed_from, T_10H + 4 * 900);
	n2 = history_export(&h, NULL, &b, second, sizeof(second));
	n3 = history_export(&h, NULL, &b, third, sizeof(third));
	CHECK_EQ(n3, HISTORY_BLOCK_SIZE(2));
	CHECK(!h.changed);
	clear();
	CHECK_EQ(history_import(&h, NULL, first, n1, &back), 0);
	CHECK_EQ(history_import(&h, NULL, second, n2, &back), 0);
	CHECK_EQ(history_import(&h, NULL, third, n3, &back), 0);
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
	n = history_export(&h, NULL, &b, buf, sizeof(buf));
	for (size_t len = 0; len < n; len++)
		CHECK_EQ(history_import(&h, NULL, buf, len, &back), -1);
	CHECK_EQ(history_import(&h, NULL, buf, n + 1, &back), -1);
	/* Its second bucket not after the first, not on a quarter, and before what it is about */
	memcpy(&word, buf + HISTORY_BLOCK_SIZE(1), sizeof(word));
	for (int i = 0; i < 3; i++) {
		static const uint32_t bad[] = { T_10H, T_10H + 901, T_10H - 900 };

		memcpy(buf + HISTORY_BLOCK_SIZE(1), &bad[i], sizeof(word));
		CHECK_EQ(history_import(&h, NULL, buf, n, &back), -1);
	}
	memcpy(buf + HISTORY_BLOCK_SIZE(1), &word, sizeof(word));
	/* Another version */
	buf[0]++;
	CHECK_EQ(history_import(&h, NULL, buf, n, &back), -1);
	buf[0]--;
	CHECK_EQ(back.id, 5);
	CHECK_EQ(h.count, 2);
	CHECK_EQ(history_import(&h, NULL, buf, n, &back), 0);
	CHECK_EQ(h.count, 2);
	CHECK_EQ(back.id, 1);
}

/* ---------------------------------------------------------------- heart rates */

static void check_rates(size_t i, uint32_t start, int offset_min, struct history_rates want)
{
	const struct history_bucket *b = history_at(&hr, i);
	struct history_rates r = history_rates(b);

	CHECK_EQ(b->start, start);
	CHECK_EQ(b->offset_min, offset_min);
	CHECK_EQ(r.low, want.low);
	CHECK_EQ(r.high, want.high);
	CHECK_EQ(r.count, want.count);
	CHECK_EQ(r.sum, want.sum);
	CHECK_EQ(r.rest_count, want.rest_count);
	CHECK_EQ(r.rest_sum, want.rest_sum);
}

#define RATES(lo, hi, n, total, at_rest, rest_total)      \
	((struct history_rates){ .low = (lo),             \
				 .high = (hi),            \
				 .count = (n),            \
				 .sum = (total),          \
				 .rest_count = (at_rest), \
				 .rest_sum = (rest_total) })

/* The lowest, the highest and the exact sums of a quarter, and of those at rest */
void test_rates_count(void)
{
	uint32_t sum = 0;

	clear();
	history_add_rate(&hr, T_10H + 5, 480, 70, false, false);
	history_add_rate(&hr, T_10H + 65, 480, 61, true, false);
	history_add_rate(&hr, T_10H + 125, 480, 62, true, false);
	history_add_rate(&hr, T_10H + 899, 480, 190, false, false);
	history_add_rate(&hr, T_10H + 900, -210, 210, true, false);
	CHECK_EQ(hr.count, 2);
	check_rates(0, T_10H, 480, RATES(61, 190, 4, 383, 2, 123));
	check_rates(1, T_10H + 900, -210, RATES(210, 210, 1, 210, 1, 210));
	CHECK(hr.changed && hr.changed_from == T_10H);

	/* As many as there is room for, and then the mean goes on, between the two */
	clear();
	for (uint32_t i = 0; i < HISTORY_RATES_MAX; i++) {
		history_add_rate(&hr, T_10H, 0, UINT8_MAX - i % 2, true, false);
		sum += UINT8_MAX - i % 2;
	}
	check_rates(0, T_10H, 0, RATES(254, 255, 31, sum, 31, sum));
	for (int i = 0; i < 200; i++)
		history_add_rate(&hr, T_10H, 0, 100, false, false);
	check_rates(0, T_10H, 0,
		    RATES(100, 255, 31, history_rates(history_at(&hr, 0)).sum, 31, sum));
	CHECK(history_rates(history_at(&hr, 0)).sum / 31 < 110);
}

/* A clock that is set: as for steps, and no quarter is there twice */
void test_rates_set(void)
{
	clear();
	history_add_rate(&hr, T_10H + 1, 0, 60, true, false);
	history_add_rate(&hr, T_10H + 901, 0, 80, false, false);
	/* Back by two seconds over the start of a quarter: one reading is one */
	history_set(&hr, T_10H + 899, 0, -2);
	CHECK_EQ(hr.count, 1);
	check_rates(0, T_10H, 0, RATES(60, 80, 2, 140, 1, 60));
	/* Back by an hour, and measured again there */
	history_add_rate(&hr, T_10H + HOUR, 0, 90, false, false);
	history_set(&hr, T_10H + 60, 0, -(int64_t)HOUR);
	history_add_rate(&hr, T_10H + 60, 0, 100, false, false);
	CHECK_EQ(hr.count, 1);
	check_rates(0, T_10H, 0, RATES(60, 100, 3, 240, 1, 60));

	/* Before anybody set it: at the time it turns out to have been */
	clear();
	history_add_rate(&hr, 100, 0, 70, false, true);
	history_add_rate(&hr, 1000, 0, 75, true, true);
	CHECK(!hr.changed);
	history_set(&hr, T_10H + 1000, 60, T_10H);
	CHECK_EQ(hr.count, 2);
	check_rates(0, T_10H, 60, RATES(70, 70, 1, 70, 0, 0));
	check_rates(1, T_10H + 900, 60, RATES(75, 75, 1, 75, 1, 75));
	CHECK(hr.changed && hr.changed_from == T_10H);

	/* After an empty battery it turns out to be still the quarter that was counting */
	clear();
	history_add_rate(&hr, T_10H + 5, 0, 60, true, false);
	history_add_rate(&hr, 5, 0, 80, false, true);
	CHECK_EQ(hr.count, 2);
	history_set(&hr, T_10H + 70, 0, T_10H + 60);
	CHECK_EQ(hr.count, 1);
	check_rates(0, T_10H, 0, RATES(60, 80, 2, 140, 1, 60));
}

static uint32_t s_random = 2463534242u;

static uint32_t random_below(uint32_t n)
{
	s_random ^= s_random << 13;
	s_random ^= s_random >> 17;
	s_random ^= s_random << 5;
	return s_random % n;
}

/*
 * A clock that is set again and again, here and there: each quarter is there once, in order, none
 * is ahead of the clock, and there is never more than was measured
 */
void test_rates_jumps(void)
{
	uint32_t now = T_10H, measured = 0, most = 0;
	int before = test_failures;

	clear();
	for (int i = 0; i < 20000 && test_failures == before; i++) {
		uint32_t n = 0;

		now += random_below(300);
		if (random_below(4) != 0) {
			history_add_rate(&hr, now, 0, (uint8_t)(40 + random_below(100)),
					 random_below(2) != 0, false);
			measured++;
		} else {
			static const int32_t spans[] = { 5, 900, 7200, 100000 };
			int32_t span = spans[random_below(4)];
			int32_t jump = (int32_t)random_below(2 * (uint32_t)span) - span;

			now += (uint32_t)jump;
			history_set(&hr, now, 0, jump);
		}
		for (size_t k = 0; k < hr.count; k++) {
			const struct history_bucket *b = history_at(&hr, k);
			struct history_rates r = history_rates(b);

			CHECK(k == 0 || history_at(&hr, k - 1)->start < b->start);
			CHECK(b->start <= now);
			CHECK(r.count > 0 && r.low >= 40 && r.high < 140);
			CHECK(r.sum >= r.count * r.low && r.sum <= r.count * r.high);
			n += r.count;
		}
		CHECK(n <= measured);
		most = n > most ? n : most;
	}
	CHECK(most > 100);
}

/* The day's lowest and highest, by the day the watch showed */
void test_rates_day(void)
{
	const int32_t day = history_day(T_10H, 480);
	uint8_t low, high;

	clear();
	history_range(&hr, day, &low, &high);
	CHECK(low == 0 && high == 0);
	history_add_rate(&hr, T_10H + 6 * HOUR - 1, 480, 70, false, false);
	history_add_rate(&hr, T_10H + 6 * HOUR, 480, 50, false, false);
	history_add_rate(&hr, T_10H + 7 * HOUR, -300, 90, false, false);
	history_range(&hr, day, &low, &high);
	CHECK(low == 70 && high == 90);
	history_range(&hr, day + 1, &low, &high);
	CHECK(low == 50 && high == 50);
	history_range(&hr, day + 2, &low, &high);
	CHECK(low == 0 && high == 0);
}

/* A quarter of the day of T_10H, n after 10:00, with a rate at rest */
static void rest_at(uint32_t n, uint8_t bpm)
{
	history_add_rate(&hr, T_10H + n * 900, 0, bpm, true, false);
}

/* The resting rate: the lowest fifth of ten quarters or more, at rest and awake */
void test_rates_resting(void)
{
	const int32_t day = history_day(T_10H, 0);

	/* Steps at 9:45, so awake until 11:45, whose quarter is not */
	clear();
	history_add(&h, T_10H - 900, 0, 10, false);
	for (uint32_t i = 0; i < 12; i++)
		rest_at(i, (uint8_t)(60 + i));
	CHECK_EQ(history_at(&hr, 7)->start, T_10H + 7 * 900);
	/* Eight of them: 10:00 to 11:45, which is two hours after the steps' quarter began */
	CHECK_EQ(history_resting(&hr, &h, day), 0);
	history_add(&h, T_10H + 900, 0, 10, false);
	/* Ten, and two of them are a fifth: 60 and 61 */
	CHECK_EQ(history_resting(&hr, &h, day), 61);
	CHECK_EQ(history_resting(&hr, &h, day - 1), 0);
	CHECK_EQ(history_resting(&hr, &h, day + 1), 0);

	/* Nine are too few */
	clear();
	history_add(&h, T_10H - 900, 0, 10, false);
	history_add(&h, T_10H + HOUR, 0, 10, false);
	for (uint32_t i = 0; i < 9; i++)
		rest_at(i, 70);
	CHECK_EQ(history_resting(&hr, &h, day), 0);
	/* The tenth is not at rest, and then there is one that is */
	history_add_rate(&hr, T_10H + 9 * 900, 0, 40, false, false);
	CHECK_EQ(history_resting(&hr, &h, day), 0);
	rest_at(10, 50);
	/* 50 and 70 */
	CHECK_EQ(history_resting(&hr, &h, day), 60);

	/* Steps in the quarter itself are none before it: whoever gets up was asleep */
	clear();
	for (uint32_t i = 0; i < 20; i++) {
		rest_at(i, 50);
		if (i == 19)
			history_add(&h, T_10H + i * 900, 0, 10, false);
	}
	CHECK_EQ(history_resting(&hr, &h, day), 0);

	/* Low at night, asleep, is not in it; 20 quarters, four of them: 62, 62, 63, 64 */
	clear();
	for (uint32_t i = 0; i < 20; i++)
		history_add_rate(&hr, T_10H - 10 * HOUR + i * 900, 0, 45, true, false);
	for (uint32_t i = 0; i < 20; i++) {
		static const uint8_t bpm[] = { 80, 64, 70, 62, 63, 66, 62 };

		history_add(&h, T_10H + i * 900 - 900, 0, 20, false);
		rest_at(i, i < sizeof(bpm) ? bpm[i] : 75);
	}
	CHECK_EQ(history_resting(&hr, &h, day), 63);

	/* The day is the one on the watch, far from UTC too */
	clear();
	history_add(&h, T_10H - 900, 840, 10, false);
	for (uint32_t i = 0; i < 24; i++) {
		history_add(&h, T_10H + i * 900, 840, 10, false);
		/* 0:00 there */
		history_add_rate(&hr, T_10H + i * 900, 840, i < 16 ? 90 : 60, true, false);
	}
	CHECK_EQ(history_resting(&hr, &h, history_day(T_10H, 840)), 60);
	CHECK_EQ(history_resting(&hr, &h, day), 0);
}

static uint8_t big[HISTORY_BLOCK_SIZE_RATES(HISTORY_MAX, HISTORY_MAX)];

/* Both in one block, and each comes back */
void test_rates_blocks(void)
{
	const struct history_block b = { .id = 77, .counter = 5 };
	struct history_block back = { 0 };
	static uint8_t second[HISTORY_BLOCK_SIZE_RATES(2, 2)];
	size_t n, n2;

	clear();
	history_add(&h, T_10H, 480, 11, false);
	n = history_export(&h, &hr, &b, big, sizeof(big));
	/* Without a heart rate it is the block that there always was */
	CHECK_EQ(n, HISTORY_BLOCK_SIZE(1));
	CHECK_EQ(big[0], 1);
	history_add(&h, T_10H + 900, 480, 12, false);
	history_add_rate(&hr, T_10H, 480, 60, true, false);
	history_add_rate(&hr, T_10H + 900, -210, 80, false, false);
	CHECK_EQ(history_export_size(&h, &hr), HISTORY_BLOCK_SIZE_RATES(1, 2));
	n2 = history_export(&h, &hr, &b, second, sizeof(second));
	CHECK_EQ(n2, HISTORY_BLOCK_SIZE_RATES(1, 2));
	CHECK(!h.changed && !hr.changed);
	/* It is not stored, and next time it is all there again */
	history_export_failed(&h, &hr, second);
	CHECK(h.changed_from == T_10H + 900 && hr.changed_from == T_10H);
	n2 = history_export(&h, &hr, &b, second, sizeof(second));
	CHECK_EQ(n2, HISTORY_BLOCK_SIZE_RATES(1, 2));

	clear();
	CHECK_EQ(history_import(&h, &hr, big, n, &back), 0);
	CHECK_EQ(hr.count, 0);
	CHECK_EQ(history_import(&h, &hr, second, n2, &back), 0);
	CHECK(back.id == 77 && back.counter == 5);
	CHECK_EQ(h.count, 2);
	CHECK_EQ(hr.count, 2);
	check_rates(0, T_10H, 480, RATES(60, 60, 1, 60, 1, 60));
	check_rates(1, T_10H + 900, -210, RATES(80, 80, 1, 80, 0, 0));
	CHECK(!h.changed && !hr.changed);

	/* The quarter goes on counting, and nobody walks: a block of heart rates alone */
	history_add_rate(&hr, T_10H + 901, -210, 90, false, false);
	n = history_export(&h, &hr, &b, big, sizeof(big));
	CHECK_EQ(n, HISTORY_BLOCK_SIZE_RATES(0, 1));
	CHECK_EQ(history_import(&h, &hr, big, n, &back), 0);
	CHECK_EQ(h.count, 2);
	CHECK_EQ(hr.count, 2);
	check_rates(1, T_10H + 900, -210, RATES(80, 90, 2, 170, 0, 0));
	/* The clock went back: nothing is left but that */
	history_set(&hr, T_10H + 899, 0, -5000);
	n = history_export(&h, &hr, &b, big, sizeof(big));
	CHECK_EQ(n, HISTORY_BLOCK_SIZE_RATES(0, 0));
	CHECK_EQ(history_import(&h, &hr, big, n, &back), 0);
	CHECK_EQ(hr.count, 1);

	/* A watch without the sensor takes the steps of it */
	clear();
	CHECK_EQ(history_import(&h, NULL, second, n2, &back), 0);
	CHECK_EQ(h.count, 1);
}

/* All there can be, in blocks as long as the log takes them */
void test_rates_full(void)
{
	const struct history_block b = { .id = 77 };
	struct history_block back;
	static uint8_t blocks[8][4096];
	static size_t sizes[8];
	size_t n = 0;

	clear();
	for (uint32_t i = 0; i < HISTORY_MAX + 5u; i++) {
		history_add(&h, T_10H + i * 900, 0, i + 1, false);
		history_add_rate(&hr, T_10H + i * 900, 0, (uint8_t)(40 + i % 100), i % 2, false);
	}
	CHECK_EQ(hr.count, HISTORY_MAX);
	while ((h.changed || hr.changed) && n < DC_ARRAY_SIZE(blocks)) {
		sizes[n] = history_export(&h, &hr, &b, blocks[n], sizeof(blocks[n]));
		CHECK(sizes[n] <= sizeof(blocks[n]));
		/* None is written for next to nothing */
		CHECK(sizes[n] > 4000 || !(h.changed || hr.changed));
		n++;
	}
	CHECK(!h.changed && !hr.changed);
	printf("  %u blocks\n", (unsigned int)n);
	clear();
	for (size_t i = 0; i < n; i++)
		CHECK_EQ(history_import(&h, &hr, blocks[i], sizes[i], &back), 0);
	CHECK_EQ(h.count, HISTORY_MAX);
	CHECK_EQ(hr.count, HISTORY_MAX);
	for (uint32_t i = 0; i < HISTORY_MAX; i++) {
		uint8_t bpm = (uint8_t)(40 + (i + 5) % 100);
		bool rest = (i + 5) % 2;

		check_bucket(i, T_10H + (i + 5) * 900, i + 6, 0);
		check_rates(i, T_10H + (i + 5) * 900, 0,
			    RATES(bpm, bpm, 1, bpm, rest, rest ? bpm : 0));
	}
}

/* A block from before there were heart rates, byte for byte, and ones that are broken */
void test_rates_bad_blocks(void)
{
	static const uint8_t old[] = {
		1,    0,    2,	  0, /* version, buckets */
		77,   0,    0,	  0, /* id */
		0x2e, 0x16, 0,	  0, /* the sensor's count, 5678 */
		0xa0, 0x8b, 0x5b, 0x69, /* from T_10H */
		0,    0,    0,	  0,	0,  0, 0,    0,
		0xa0, 0x8b, 0x5b, 0x69, 11, 0, 0,    0x1e, /* 11 steps, at 480 minutes */
		0x24, 0x8f, 0x5b, 0x69, 22, 0, 0xe0, 0xf2, /* 22 steps, at -210 */
	};
	const struct history_block b = { .id = 1 };
	struct history_block back = { .id = 5 };
	size_t n;

	clear();
	history_add_rate(&hr, T_10H - 900, 0, 60, true, false);
	hr.changed = false;
	CHECK_EQ(history_import(&h, &hr, old, sizeof(old), &back), 0);
	CHECK(back.id == 77 && back.counter == 5678 && !back.unset);
	CHECK_EQ(h.count, 2);
	check_bucket(0, T_10H, 11, 480);
	check_bucket(1, T_10H + 900, 22, -210);
	CHECK_EQ(hr.count, 1);

	clear();
	history_add(&h, T_10H, 0, 1, false);
	history_add_rate(&hr, T_10H, 0, 60, true, false);
	history_add_rate(&hr, T_10H + 900, 0, 70, false, false);
	n = history_export(&h, &hr, &b, big, sizeof(big));
	back.id = 5;
	for (size_t len = 0; len < n; len++)
		CHECK_EQ(history_import(&h, &hr, big, len, &back), -1);
	CHECK_EQ(history_import(&h, &hr, big, n + 1, &back), -1);
	/* A bucket that is not after the other, off a quarter, before what it is about; none in it,
	 * a mean that is not between the two; another version, and that of steps alone */
	for (int i = 0; i < 7; i++) {
		static const uint32_t start[] = { T_10H, T_10H + 901, T_10H - 900 };
		uint8_t *second = big + HISTORY_BLOCK_SIZE_RATES(1, 1), was[12], version = big[0];

		memcpy(was, second, sizeof(was));
		if (i < 3)
			memcpy(second, &start[i], 4);
		else if (i == 3)
			memset(second + 4, 0, 8);
		else if (i == 4)
			second[4]--, second[5]--;
		else
			big[0] = i == 5 ? 3 : 1;
		CHECK_EQ(history_import(&h, &hr, big, n, &back), -1);
		memcpy(second, was, sizeof(was));
		big[0] = version;
	}
	CHECK_EQ(back.id, 5);
	CHECK_EQ(hr.count, 2);
	CHECK_EQ(history_import(&h, &hr, big, n, &back), 0);
	CHECK_EQ(hr.count, 2);

	/* Nothing that a flash may say takes it past its end, or makes up a rate */
	for (int i = 0; i < 20000; i++) {
		size_t len = random_below(2) ? n : random_below(200);
		uint8_t any[200];

		memcpy(any, big, n);
		for (uint32_t k = 1 + random_below(4); k > 0; k--)
			any[random_below(sizeof(any))] = (uint8_t)random_below(256);
		if (history_import(&h, &hr, any, len, &back) != 0)
			continue;
		for (size_t k = 0; k < hr.count; k++) {
			struct history_rates r = history_rates(history_at(&hr, k));

			CHECK(r.count != 0 && r.low != 0 && r.low <= r.high);
			CHECK(r.sum >= r.count * r.low && r.sum <= r.count * r.high);
		}
	}
}
