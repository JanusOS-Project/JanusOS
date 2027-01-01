// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time of a score (services/haptics/score.h), by tables: which arguments are a score, and
 * which pulse comes next at a time and how long until then. test_haptics.c plays them.
 */
#include "harness.h"

#include "haptics/score.h"

#include <string.h>

#define MOST 300

/* Two pulses a second for three seconds, from 5000 on */
static const struct dc_haptics_score base = {
	.start_ms = 5000,
	.round_ms = 1000,
	.rounds = 3,
	.count = 2,
	.pulse = { { 0, 20 }, { 500, 30 } },
};

/* A change to base, and whether it is a score then */
#define VALID(ok, ...)                               \
	do {                                         \
		struct dc_haptics_score s = base;    \
		__VA_ARGS__;                         \
		CHECK_EQ(score_valid(&s, MOST), ok); \
	} while (0)

void test_score_valid(void)
{
	VALID(true, (void)0);
	VALID(false, s.rounds = 0);
	VALID(true, s.rounds = 255);
	VALID(false, s.round_ms = DC_HAPTICS_ROUND_LEAST_MS - 1);
	VALID(true, s.round_ms = DC_HAPTICS_ROUND_MOST_MS);
	VALID(false, s.round_ms = DC_HAPTICS_ROUND_MOST_MS + 1);
	VALID(false, s.count = 0);
	VALID(false, s.count = DC_HAPTICS_PULSES + 1);
	/* The third pulse is all zero: before the second one, and of no length */
	VALID(false, s.count = 3);
	/* A length */
	VALID(false, s.pulse[0].on_ms = 0);
	VALID(true, s.pulse[0].on_ms = MOST);
	VALID(false, s.pulse[0].on_ms = MOST + 1);
	/* In order: touching is over before, one ms less is not */
	VALID(true, s.pulse[1].at_ms = 20);
	VALID(false, s.pulse[1].at_ms = 19);
	VALID(false, s.pulse[0].at_ms = 600);
	/* Within the round */
	VALID(true, s.pulse[1].at_ms = 970);
	VALID(false, s.pulse[1].at_ms = 971);
	VALID(false, s.pulse[1].at_ms = 65535);

	/* As many as fit */
	struct dc_haptics_score s = base;

	s.count = DC_HAPTICS_PULSES;
	for (unsigned i = 0; i < DC_HAPTICS_PULSES; i++) {
		s.pulse[i].at_ms = (uint16_t)(i * 40);
		s.pulse[i].on_ms = 40;
	}
	CHECK(score_valid(&s, MOST));
	s.pulse[DC_HAPTICS_PULSES - 1].on_ms = 81;
	CHECK(!score_valid(&s, MOST));
}

/* At now, from pulse first on: the next is number, in wait ms, or none if number is OVER */
#define OVER UINT32_MAX
struct next_case {
	uint32_t now, first, number, wait;
};

static void check_next(const struct dc_haptics_score *s, const struct next_case *c, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		struct score_pulse p = { .number = OVER };
		bool more = score_next(s, c[i].first, c[i].now, &p);

		CHECK_EQ(more, c[i].number != OVER);
		CHECK_EQ(p.number, c[i].number);
		if (!more)
			continue;
		CHECK_EQ(p.wait_ms, c[i].wait);
		CHECK_EQ(p.on_ms, s->pulse[c[i].number % s->count].on_ms);
	}
}

void test_score_next(void)
{
	static const struct next_case cases[] = {
		/* Before the start, at it, and on time */
		{ 2000, 0, 0, 3000 },
		{ 4999, 0, 0, 1 },
		{ 5000, 0, 0, 0 },
		/* Played already: the one after it */
		{ 5000, 1, 1, 500 },
		{ 5020, 1, 1, 480 },
		/* Late: up to 40 ms it still counts, and then the next one does */
		{ 5040, 0, 0, 0 },
		{ 5041, 0, 1, 459 },
		{ 5540, 1, 1, 0 },
		{ 5541, 1, 2, 459 },
		/* A start in the past: its rounds are gone through at once */
		{ 6000, 0, 2, 0 },
		{ 6040, 0, 2, 0 },
		{ 6041, 0, 3, 459 },
		{ 7499, 0, 5, 1 },
		/* The last pulse, and all rounds over */
		{ 7540, 5, 5, 0 },
		{ 7540, 6, OVER, 0 },
		{ 7541, 0, OVER, 0 },
		{ 8000, 0, OVER, 0 },
		{ 5000U + 0x7fffffffU, 0, OVER, 0 },
		/* Half the clock's circle away it lies ahead */
		{ 5000U + 0x80000000U, 0, 0, 0x80000000U },
	};
	struct dc_haptics_score s = base;

	check_next(&s, cases, sizeof(cases) / sizeof(cases[0]));

	/* The same shifted, so that the uptime wraps in the middle of it */
	for (uint32_t i = 0; i <= 6; i++) {
		struct next_case moved[sizeof(cases) / sizeof(cases[0])];
		uint32_t by = 0u - 5000 - i * 500;

		memcpy(moved, cases, sizeof(cases));
		for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++)
			moved[k].now += by;
		s.start_ms = base.start_ms + by;
		check_next(&s, moved, sizeof(cases) / sizeof(cases[0]));
	}
}

/* The longest there is, 255 rounds of a minute: the last pulse, and nothing after it */
void test_score_longest(void)
{
	static const struct next_case cases[] = {
		{ 254 * 60000 + 59000, 0, 254, 700 },
		{ 254 * 60000 + 59740, 0, 254, 0 },
		{ 254 * 60000 + 59741, 0, OVER, 0 },
	};
	struct dc_haptics_score s = {
		.round_ms = 60000, .rounds = 255, .count = 1, .pulse = { { 59700, 300 } }
	};

	CHECK(score_valid(&s, MOST));
	check_next(&s, cases, sizeof(cases) / sizeof(cases[0]));
}
