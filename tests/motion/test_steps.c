// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Steps and walks in movements made up here: what counts, when it comes out, and what does not.
 * bare is the counter without the recognition of walks in front of it. It shows that a movement
 * that gives nothing would have given something.
 */
#include <zephyr/sys/util.h>

#include "../common/check.h"
#include "cases.h"
#include "health/steps.h"

#include <string.h>

#define HZ 50

struct run {
	struct step_stream stream;
	struct stepcount bare;
	int32_t sum[3];
	unsigned used, bare_steps;
	/* Steps are made of this phase, 360000 to one */
	uint32_t phase, frames;
};

/* 1000 sin(degrees), by Bhaskara's formula: within 2 */
static int wave(uint32_t degrees)
{
	int half = (int)(degrees % 180), part = half * (180 - half);
	int up = 4000 * part / (40500 - part);

	return degrees % 360 < 180 ? up : -up;
}

static unsigned feed(struct run *r, const struct motion_sample *s, bool gap)
{
	uint32_t squared = 0;

	if (gap) {
		stepcount_init(&r->bare);
		memset(r->sum, 0, sizeof(r->sum));
		r->used = 0;
	}
	r->frames++;
	r->sum[0] += s->x;
	r->sum[1] += s->y;
	r->sum[2] += s->z;
	if (++r->used == 4) {
		for (int i = 0; i < 3; i++) {
			int64_t counts = (int64_t)r->sum[i] * 8192 / 4000;

			squared += (uint32_t)(counts * counts);
			r->sum[i] = 0;
		}
		r->used = 0;
		r->bare_steps += (unsigned)stepcount_new(&r->bare, squared);
	}
	return steps_feed(&r->stream, s, 1, gap);
}

/* A frame of a gait of mhz thousandths of a step a second, shaking by about mg from peak to peak */
static struct motion_sample gait(struct run *r, unsigned mhz, int mg)
{
	struct motion_sample s;
	uint32_t step;

	r->phase = (r->phase + mhz * 360 / HZ) % 720000;
	step = r->phase / 1000;
	/* The foot's shock has a harmonic, and the arm swings once in two steps */
	s.z = (int16_t)(1000 + mg * (wave(step) * 2 + wave(2 * step + 60)) / 5000);
	s.x = (int16_t)(200 * wave(step / 2) / 1000);
	s.y = 0;
	return s;
}

static unsigned walk(struct run *r, unsigned seconds, unsigned mhz, int mg)
{
	unsigned steps = 0;

	for (unsigned i = 0; i < seconds * HZ; i++) {
		struct motion_sample s = gait(r, mhz, mg);

		steps += feed(r, &s, r->frames == 0);
	}
	return steps;
}

static unsigned rest(struct run *r, unsigned seconds)
{
	const struct motion_sample still = { .z = 1000 };
	unsigned steps = 0;

	for (unsigned i = 0; i < seconds * HZ; i++)
		steps += feed(r, &still, r->frames == 0);
	return steps;
}

static uint32_t draw(uint32_t *seed, uint32_t from, uint32_t to)
{
	*seed = *seed * 1664525U + 1013904223U;
	return from + (*seed >> 8) % (to - from);
}

/*
 * An arm that washes up or puts things away: six to eight strokes at the pace of steps, which the
 * counter alone takes for some, then another pose of the hand and a moment of rest in it. No burst
 * is as long as what begins a walk. Strokes without a pause, as in sweeping, or right after a walk
 * can pass for one. They are no case here.
 */
static unsigned work(struct run *r, unsigned seconds, uint32_t seed)
{
	unsigned steps = 0, strokes = 0, left = 0, length = 1, pause = 0;
	int mg = 0, tilt = 0;

	for (unsigned i = 0; i < seconds * HZ; i++) {
		struct motion_sample s;

		if (left == 0 && strokes == 0 && pause == 0) {
			strokes = draw(&seed, 6, 9);
			pause = draw(&seed, HZ * 2, HZ * 7 / 2);
			tilt = (int)draw(&seed, 0, 700);
		}
		if (left == 0 && strokes != 0) {
			strokes--;
			left = length = draw(&seed, HZ * 2 / 5, HZ * 11 / 20);
			mg = (int)draw(&seed, 300, 1200);
		}
		s.z = (int16_t)(1000 - tilt / 2);
		s.x = (int16_t)tilt;
		s.y = (int16_t)(tilt / 3);
		if (left != 0) {
			s.z += (int16_t)(mg * wave((length - left) * 360 / length) / 2000);
			left--;
		} else {
			pause--;
		}
		steps += feed(r, &s, r->frames == 0);
	}
	return steps;
}

static void test_gaits(void)
{
	static const struct {
		unsigned mhz;
		int mg;
	} gaits[] = {
		{ 1400, 500 },	{ 1500, 400 }, { 1500, 900 },  { 1800, 400 },  { 1800, 800 },
		{ 2000, 1500 }, { 2200, 900 }, { 2600, 3000 }, { 2900, 3500 },
	};

	for (unsigned i = 0; i < ARRAY_SIZE(gaits); i++) {
		struct run r = { 0 };
		unsigned steps = walk(&r, 60, gaits[i].mhz, gaits[i].mg);
		unsigned made = gaits[i].mhz * 60 / 1000;

		if (steps + 3 < made || steps > made + 1 || steps != r.stream.total)
			printf("  %u mHz, %d mg: %u of %u steps, the counter alone %u\n",
			       gaits[i].mhz, gaits[i].mg, steps, made, r.bare_steps);
		CHECK(steps + 3 >= made && steps <= made + 1);
		CHECK(steps == r.stream.total);
	}
}

/* As fast as a run, but without its force: a brush, a whisk, a cloth */
static void test_fast_hand(void)
{
	struct run r = { 0 };

	CHECK(walk(&r, 60, 2900, 500) == 0);
	CHECK(r.bare_steps > 100);
}

static void test_work(void)
{
	unsigned bare = 0, steps = 0;

	for (uint32_t seed = 1; seed <= 5; seed++) {
		struct run r = { 0 };

		steps += work(&r, 120, seed);
		bare += r.bare_steps;
	}
	if (steps != 0 || bare < 200)
		printf("  ten minutes of work: %u steps, the counter alone %u\n", steps, bare);
	CHECK(steps == 0);
	CHECK(bare > 200);
}

/* The first steps of a walk come late, all together, and none is lost */
static void test_confirmation(void)
{
	struct run r = { 0 };
	unsigned first = 0, at = 0;

	rest(&r, 10);
	for (unsigned i = 0; i < 20 * HZ; i++) {
		struct motion_sample s = gait(&r, 1800, 700);
		unsigned steps = feed(&r, &s, false);

		if (first == 0 && steps != 0) {
			first = steps;
			at = i;
			CHECK(r.stream.total == r.bare_steps);
		}
		/* From then on each step comes when it is counted */
		if (first != 0)
			CHECK(r.stream.total == r.bare_steps);
	}
	CHECK(at >= 4 * HZ && at <= 8 * HZ);
	CHECK(first >= 7 && first <= 8 * 18 / 10);
	CHECK(r.stream.total >= 34 && r.stream.total <= 36);
}

static void test_pauses(void)
{
	struct run r = { 0 };
	unsigned before;

	/* A door: the walk goes on, and is not confirmed anew */
	walk(&r, 20, 1800, 700);
	rest(&r, 3);
	before = r.stream.total;
	CHECK(before == r.bare_steps);
	CHECK(walk(&r, 6, 1800, 700) != 0);
	walk(&r, 14, 1800, 700);
	CHECK(r.stream.total == r.bare_steps && r.stream.total >= 68);

	/* A few steps are no walk, and neither are a few more a while later */
	r = (struct run){ 0 };
	for (int i = 0; i < 5; i++) {
		CHECK(walk(&r, 4, 1800, 700) == 0);
		CHECK(rest(&r, 20) == 0);
	}
	CHECK(r.bare_steps >= 15);
	/* Nor do they count with a walk that comes later */
	before = r.bare_steps;
	walk(&r, 30, 1800, 700);
	CHECK(r.stream.total == r.bare_steps - before);
}

/* Confirmed steps stay, waiting ones go, and the walk after it is a new one */
static void test_gap(void)
{
	struct run r = { 0 };
	struct motion_sample s = { .z = 1000 };
	uint32_t before;

	walk(&r, 20, 1800, 700);
	before = r.stream.total;
	CHECK(before >= 34);
	CHECK(feed(&r, &s, true) == 0);
	CHECK(r.stream.total == before && r.stream.used == 1);
	CHECK(walk(&r, 5, 1800, 700) == 0);
	CHECK(feed(&r, &s, true) == 0);
	CHECK(rest(&r, 12) == 0);
	CHECK(r.stream.total == before);
	walk(&r, 20, 1800, 700);
	CHECK(r.stream.total >= before + 34 && r.stream.total <= before + 36);
}

/* How long a walk was, for the reminder to get up: within a few seconds, whatever it is like */
static void test_walked(void)
{
	struct run r = { 0 };
	uint32_t before;

	rest(&r, 10);
	for (unsigned i = 0; i < 5 * HZ; i++) {
		struct motion_sample s = gait(&r, 1800, 700);

		feed(&r, &s, false);
	}
	/* Not before it is sure to be one, and then from its beginning */
	CHECK(r.stream.walked_ms == 0);
	walk(&r, 55, 1800, 700);
	CHECK(r.stream.walked_ms >= 57000 && r.stream.walked_ms <= 61000);
	/* A door belongs to it once the walk goes on; what is no more than its end does not */
	before = r.stream.walked_ms;
	rest(&r, 5);
	walk(&r, 10, 1800, 700);
	CHECK(r.stream.walked_ms >= before + 13000 && r.stream.walked_ms <= before + 16000);
	before = r.stream.walked_ms;
	rest(&r, 60);
	CHECK(r.stream.walked_ms <= before + 4000);
	/* Two walks are two: the minute between them is not one */
	before = r.stream.walked_ms;
	walk(&r, 20, 1800, 700);
	CHECK(r.stream.walked_ms >= before + 17000 && r.stream.walked_ms <= before + 21000);

	/* What is no walk has no time, and a gap takes none away */
	r = (struct run){ 0 };
	work(&r, 120, 3);
	CHECK(r.stream.walked_ms == 0);
	walk(&r, 20, 1800, 700);
	before = r.stream.walked_ms;
	CHECK(before != 0);
	rest(&r, 2);
	feed(&r, &(struct motion_sample){ .z = 1000 }, true);
	rest(&r, 20);
	CHECK(r.stream.walked_ms >= before && r.stream.walked_ms <= before + 2000);
}

static void test_batches(void)
{
	static const unsigned sizes[] = { 1, 3, 4, 10, 13, 32 };
	uint32_t totals[ARRAY_SIZE(sizes)];

	for (unsigned n = 0; n < ARRAY_SIZE(sizes); n++) {
		struct step_stream s = { 0 };
		struct motion_sample batch[32];
		struct run r = { 0 };
		unsigned used = 0, told = 0;
		bool gap = true;

		for (unsigned i = 0; i < 60 * HZ; i++) {
			batch[used++] = i % (20 * HZ) < 15 * HZ ?
						gait(&r, 1700, 600) :
						(struct motion_sample){ .z = 1000 };
			if (used < sizes[n] && i != 60 * HZ - 1)
				continue;
			told += steps_feed(&s, batch, used, gap);
			gap = false;
			used = 0;
		}
		totals[n] = s.total;
		CHECK(told == s.total);
	}
	CHECK(totals[0] > 60);
	for (unsigned n = 1; n < ARRAY_SIZE(sizes); n++)
		CHECK(totals[n] == totals[0]);
}

/* Whatever a sensor says, nothing overflows, and the stream is good afterwards */
static void test_extremes(void)
{
	static const int16_t ends[] = { INT16_MIN, INT16_MAX, 0, 4094, -4096 };
	struct run r = { 0 };
	uint32_t seed = 7, before;

	for (unsigned i = 0; i < 120 * HZ; i++) {
		struct motion_sample s = {
			.x = ends[draw(&seed, 0, ARRAY_SIZE(ends))],
			.y = ends[draw(&seed, 0, ARRAY_SIZE(ends))],
			.z = ends[draw(&seed, 0, ARRAY_SIZE(ends))],
		};

		feed(&r, &s, i == 0);
	}
	rest(&r, 30);
	/* An hour: longer than any count of looks in a row */
	before = r.stream.total;
	walk(&r, 3600, 1800, 700);
	CHECK(r.stream.total >= before + 6470 && r.stream.total <= before + 6485);
}

void test_steps(void)
{
	test_gaits();
	test_fast_hand();
	test_work();
	test_confirmation();
	test_pauses();
	test_gap();
	test_walked();
	test_batches();
	test_extremes();
}
