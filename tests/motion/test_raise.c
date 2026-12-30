// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Turns of the wrist, made up from how an arm moves.
 *
 * A pose is told by two angles. The pitch turns the dial about the forearm: at 0 it faces the
 * ceiling, at 90 the wearer, at -90 it faces away. The slope is that of the forearm: at 90 it
 * hangs, on the one arm with the hand toward the crown, on the other away from it.
 */
#include <math.h>
#include <stdlib.h>
#include <zephyr/sys/util.h>

#include "../common/check.h"
#include "datacenter/topics/topics.h"
#include "health/motion.h"
#include "health/motion_idle.h"
#include "health/wrist.h"
#include "cases.h"

struct pose {
	int pitch, slope;
};

/* An arm, the sensor on it, and what the rule says of them */
struct arm {
	struct wrist wrist;
	struct motion_idle idle;
	struct pose pose;
	enum motion_boundary boundary;
	uint32_t ms, turn_ms, raise_ms, lower_ms;
	unsigned raises, turns, overs, lowers, backs, noise;
	int side; /* 1 or -1 */
	int tremor, shock; /* mg */
	float view; /* how large the dial looks to the eyes, 1 at most */
	bool off, lit, used, pending, parked, stays_dark;
	bool until_turn; /* stop the arm there */
};

static const struct pose hanging = { 0, 85 };
static const struct pose typing = { -25, 10 };
static const struct pose sideways = { -90, 0 };
static const struct pose flat = { 0, 0 };
static const struct pose reading = { 45, 5 };
/* Hands on a keyboard hold the dial level. Eyes on the screen behind it read a steep one. */
static const struct pose keys = { 0, 3 };
static const struct pose steep = { 70, -4 };

static struct arm arm_at(struct pose pose, int side)
{
	/* The time wraps in most cases. */
	return (struct arm){ .pose = pose,
			     .side = side,
			     .ms = UINT32_MAX - 1500,
			     .noise = 1,
			     .boundary = MOTION_RESET };
}

/* Repeatable noise of up to size to either side */
static int noise(struct arm *a, int size)
{
	a->noise = a->noise * 1103515245U + 12345U;
	return size ? (int)(a->noise >> 16) % (2 * size + 1) - size : 0;
}

static struct motion_sample reading_of(struct arm *a, float pitch, float slope)
{
	const float rad = 3.14159265f / 180;
	float level = 1000 * cosf(slope * rad);
	/* A trembling hand turns to and fro nine times a second. */
	int tremor = (int)(a->tremor * sinf(a->ms % 1000 * 9 * 2 * 3.14159265f / 1000));

	/* The eyes look at a dial pitched by 35 degrees. */
	a->view = cosf(slope * rad) * cosf((pitch - 35) * rad);
	return (struct motion_sample){
		.x = a->side * 1000 * sinf(slope * rad) + noise(a, 8) + noise(a, a->shock),
		.y = -level * sinf(pitch * rad) + noise(a, 8) + tremor + noise(a, a->shock),
		.z = level * cosf(pitch * rad) + noise(a, 8) + noise(a, a->shock),
	};
}

/* One sample. After a turn was announced exactly one answer has to follow, in time. */
static enum wrist_event feed(struct arm *a, const struct motion_sample *s)
{
	enum wrist_event e;

	e = wrist_sample(&a->wrist, s, a->ms, !a->off, !a->lit, a->boundary);
	if (e == WRIST_TURN) {
		CHECK(!a->pending);
		a->pending = true;
		a->turn_ms = a->ms;
		a->turns++;
	} else if (e == WRIST_RAISE || e == WRIST_TURN_OVER) {
		CHECK(a->pending || e == WRIST_RAISE);
		a->pending = false;
		a->overs += e == WRIST_TURN_OVER;
	}
	CHECK(!a->pending || a->ms - a->turn_ms < RAISE_TURN_MS);
	if (e == WRIST_RAISE) {
		CHECK(!a->lit && !a->off);
		CHECK(a->view > 0.68f);
		a->raises++;
		a->raise_ms = a->ms;
	}
	if (e == WRIST_LOWER || e == WRIST_BACK) {
		CHECK(a->lit);
		a->lit = e == WRIST_BACK && a->used;
		a->lowers += e == WRIST_LOWER;
		a->backs += e == WRIST_BACK;
		a->lower_ms = a->ms;
	}
	/* The screen takes a moment to light. */
	if (a->raises && a->ms - a->raise_ms == 100 && !a->stays_dark)
		a->lit = true;
	a->boundary = MOTION_CONTINUE;
	return e;
}

/* Turn to a pose the way arms do, slowly at first and at the end. The same pose is a rest. The
 * stream stops after four seconds of it, and goes on when the arm moves.
 */
static void turn(struct arm *a, struct pose to, uint32_t ms)
{
	const struct pose from = a->pose;

	for (uint32_t t = MOTION_SAMPLE_MS; t <= ms && !(a->until_turn && a->pending);
	     t += MOTION_SAMPLE_MS) {
		float u = (float)t / ms, part = u * u * u * (10 - 15 * u + 6 * u * u);
		struct motion_sample s;

		a->ms += MOTION_SAMPLE_MS;
		s = reading_of(a, from.pitch + (to.pitch - from.pitch) * part,
			       from.slope + (to.slope - from.slope) * part);
		if (a->parked) {
			if (!pose_changed(&s, &a->idle.anchor))
				continue;
			a->parked = false;
			a->boundary = MOTION_RESUME;
		}
		if (motion_quiet(&a->idle, &s, 1, a->boundary != MOTION_CONTINUE))
			a->parked = true;
		feed(a, &s);
	}
	a->pose = to;
}

static void stay(struct arm *a, uint32_t ms)
{
	turn(a, a->pose, ms);
}

/* The time-out turns the screen off again. */
static void darken(struct arm *a)
{
	a->lit = false;
	a->raises = a->turns = a->overs = a->lowers = a->backs = 0;
	a->used = false;
}

static void test_looks(void)
{
	static const struct {
		struct pose from, to;
	} looks[] = {
		{ hanging, reading },	 { typing, reading },	    { sideways, reading },
		{ hanging, { 20, 10 } }, { sideways, { 20, 0 } },   { typing, { 70, 0 } },
		{ keys, steep },	 { { -12, 5 }, { 76, 0 } },
	};
	static const uint16_t times[] = { 260, 400, 700, 1200, 2400 };

	for (unsigned n = 0; n < ARRAY_SIZE(looks) * ARRAY_SIZE(times) * 4; n++) {
		uint32_t ms = times[n / 4 % ARRAY_SIZE(times)], end;
		struct arm a = arm_at(looks[n / 4 / ARRAY_SIZE(times)].from, n & 1 ? 1 : -1);
		unsigned before = test_failures;

		a.tremor = n & 2 ? 60 : 0;
		stay(&a, 2000);
		CHECK(!a.raises && !a.turns);
		turn(&a, looks[n / 4 / ARRAY_SIZE(times)].to, ms);
		end = a.ms;
		stay(&a, 1500);
		CHECK_EQ(a.raises, 1);
		CHECK((int32_t)(a.raise_ms - end) <= 200);
		/* The screen gets some time to prepare, little of it for a quick or slow arm. */
		CHECK(ms < 400 || a.turns);
		CHECK(ms < 400 || ms > 1200 || a.raise_ms - a.turn_ms >= 40);
		if (test_failures != (int)before)
			printf("  look %u: raise %d ms after %u ms, announced %d ms before\n", n,
			       (int)(a.raise_ms - end), ms, (int)(a.raise_ms - a.turn_ms));
	}
}

/* The arm moves, but nobody turns the dial to the eyes. */
static void test_no_looks(void)
{
	static const struct {
		struct pose from, to;
		uint16_t ms;
	} moves[] = {
		{ { -10, 10 }, flat, 300 }, /* the hand laid down from the keys */
		{ flat, { 0, 25 }, 500 }, /* and moved about on the table */
		{ { 60, 0 }, { 25, 0 }, 400 }, /* reading on */
		{ reading, { 10, 40 }, 400 }, /* away */
		{ hanging, { -45, 20 }, 500 }, /* up to something in front */
		{ typing, { -60, 30 }, 300 },
		{ { -90, 0 }, { 170, 0 }, 700 }, /* past the eyes, without a stop */
		{ steep, keys, 400 }, /* back to the keys */
		{ steep, { -15, 5 }, 250 },
		{ keys, { 25, 38 }, 500 }, /* to the face, 3 or 9 o'clock up */
	};
	/* the arm held straight out, or the hand laid down */
	static const struct pose level[] = { flat, { 8, 0 }, { 5, -10 }, { -5, 10 } };

	for (unsigned n = 0; n < ARRAY_SIZE(moves) * 2; n++) {
		struct arm a = arm_at(moves[n / 2].from, n & 1 ? 1 : -1);
		unsigned before = test_failures;

		stay(&a, 2000);
		turn(&a, moves[n / 2].to, moves[n / 2].ms);
		stay(&a, 2000);
		CHECK(!a.raises);
		CHECK_EQ(a.turns, a.overs);
		if (test_failures != (int)before)
			printf("  move %u\n", n);
	}
	/* Not even the panel gets its power for that. */
	for (unsigned n = 0; n < ARRAY_SIZE(level) * 6; n++) {
		struct arm a = arm_at(n & 2 ? sideways : hanging, n & 1 ? 1 : -1);

		stay(&a, 2000);
		turn(&a, level[n / 6], 300 + n % 3 * 300);
		stay(&a, 2000);
		CHECK(!a.raises && !a.turns);
	}
}

/* The screen goes dark soon after the arm went down, from whatever pose a raise can end in and
 * however short the look was. It stays lit as long as the arm is up.
 */
static void test_down(void)
{
	static const struct pose ends[] = {
		reading, steep, { 78, 0 }, { 40, 40 }, { 65, -30 }, { 20, -30 }, { 35, 0 },
	};

	for (unsigned n = 0; n < ARRAY_SIZE(ends) * 4; n++) {
		struct arm a = arm_at(n & 2 ? sideways : hanging, n & 1 ? 1 : -1);
		const struct arm before = a;
		unsigned failures = test_failures;

		for (uint32_t look = 0; look <= 6000; look = look ? look * 4 : 100) {
			a = before;
			stay(&a, 2000);
			turn(&a, ends[n / 4], 500);
			stay(&a, look);
			CHECK(a.raises == 1 && !a.lowers && !a.backs);
			turn(&a, hanging, 500);
			stay(&a, 300);
			CHECK_EQ(a.lowers, 1);
		}
		if (test_failures != (int)failures)
			printf("  end %u\n", n);
	}

	/* A key that lights the screen later is not the raise. Nothing is known of a view then. */
	for (int late = 0; late < 2; late++) {
		struct arm a = arm_at(hanging, 1);

		a.stays_dark = true;
		stay(&a, 2000);
		turn(&a, reading, 500);
		CHECK_EQ(a.raises, 1);
		turn(&a, hanging, 300);
		stay(&a, late * 1000);
		a.lit = true;
		stay(&a, 1000);
		CHECK_EQ(a.lowers, !late);
	}
}

/* A look from the keys and the way back, again and again. Neither the screen that went dark over
 * a dial still up nor the hands on the keys are a look.
 */
static void test_keys(void)
{
	static const struct pose at[] = { { 0, 3 }, { -10, 0 }, { 9, 0 } };

	for (unsigned n = 0; n < ARRAY_SIZE(at) * 4; n++) {
		struct arm a = arm_at(at[n / 4], n & 1 ? 1 : -1);

		stay(&a, 2000 + n % 4 * MOTION_SAMPLE_MS);
		for (int i = 0; i < 4; i++) {
			darken(&a);
			turn(&a, steep, 300);
			stay(&a, 2000);
			CHECK_EQ(a.raises, 1);
			/* One turn, told until the raise */
			CHECK(a.turns == 1 && !a.overs);
			darken(&a);
			stay(&a, 500);
			turn(&a, at[n / 4], 400);
			stay(&a, 1500);
			CHECK_EQ(a.raises, 0);
		}
	}
}

/* A look ends when the hand is back where it was, though the dial is in view there, or lies on a
 * desk. It does not end while somebody reads.
 */
static void test_back(void)
{
	static const struct {
		struct pose from, look, to;
	} looks[] = {
		{ keys, steep, keys },
		{ keys, { 45, 0 }, { 5, 8 } },
		{ { -10, 0 }, reading, { -12, -5 } },
		{ { 10, 0 }, steep, { 14, 5 } },
		{ typing, reading, typing },
		{ { 30, 50 }, reading, { 30, 45 } },
		{ hanging, steep, flat },
		{ hanging, reading, { -5, 10 } },
		{ sideways, { 40, 0 }, { 3, -10 } },
	};
	static const struct {
		struct pose from, look, on;
	} glances[] = {
		{ hanging, { 20, 0 }, { 2, 5 } }, { hanging, { 30, 10 }, { -3, 0 } },
		{ hanging, steep, { 15, 0 } },	  { keys, steep, { 40, 10 } },
		{ keys, reading, { 28, 0 } },	  { keys, { 36, 0 }, { 24, 0 } },
		{ { 10, 0 }, steep, { 42, 0 } },
	};

	for (unsigned n = 0; n < ARRAY_SIZE(looks) * 4; n++) {
		struct arm a = arm_at(looks[n / 4].from, n & 1 ? 1 : -1);
		unsigned before = test_failures;
		uint32_t end;

		a.tremor = n & 2 ? 60 : 0;
		stay(&a, 2000);
		for (uint32_t look = 500; look <= 8000; look *= 4) {
			darken(&a);
			turn(&a, looks[n / 4].look, 400);
			stay(&a, look);
			CHECK(a.raises == 1 && !a.lowers && !a.backs);
			turn(&a, looks[n / 4].to, 500);
			end = a.ms;
			stay(&a, 1000);
			CHECK_EQ(a.lowers + a.backs, 1);
			CHECK((int32_t)(a.lower_ms - end) <= 400);
			/* and dark it stays */
			CHECK_EQ(a.raises, 1);
			turn(&a, looks[n / 4].from, 600);
			stay(&a, 1500);
		}
		if (test_failures != (int)before)
			printf("  look %u\n", n);
	}

	for (unsigned n = 0; n < ARRAY_SIZE(glances) * 4; n++) {
		struct arm a = arm_at(glances[n / 4].from, n & 1 ? 1 : -1);
		unsigned before = test_failures;

		a.tremor = n & 2 ? 60 : 0;
		stay(&a, 2000);
		turn(&a, glances[n / 4].look, 500);
		stay(&a, 1000);
		turn(&a, glances[n / 4].on, 700);
		stay(&a, 7000);
		/* A knock is no higher pose to come down from. */
		for (int k = 0; k < 3; k++) {
			const struct motion_sample hit = { .y = -2600, .z = 1600 };

			a.ms += MOTION_SAMPLE_MS;
			feed(&a, &hit);
		}
		stay(&a, 1000);
		CHECK(a.raises == 1 && !a.lowers && !a.backs);
		if (test_failures != (int)before)
			printf("  glance %u\n", n);
	}
}

/* What the health service says of a hand that is put back, and what ends that */
static void test_back_again(void)
{
	struct arm a = arm_at(keys, 1), look;

	stay(&a, 2000);
	turn(&a, steep, 400);
	stay(&a, 1000);
	CHECK(a.raises == 1 && a.lit);
	look = a;
	/* Not for good */
	turn(&a, keys, 240);
	turn(&a, steep, 240);
	stay(&a, 2000);
	CHECK(!a.backs && a.lit);

	/* On a watch that is used it is told once each time. An arm that hangs still ends it. */
	a = look;
	a.used = true;
	for (unsigned i = 1; i <= 3; i++) {
		turn(&a, keys, 400);
		stay(&a, 3000);
		CHECK(a.backs == i && !wrist_following(&a.wrist));
		turn(&a, steep, 400);
		stay(&a, 1000);
	}
	CHECK(a.lit && !a.lowers);
	turn(&a, hanging, 500);
	stay(&a, 300);
	CHECK(!a.lit && a.lowers == 1);

	/* The next look is one of its own: a flat one, though the last was steep. */
	stay(&a, 2000);
	darken(&a);
	turn(&a, (struct pose){ 20, 0 }, 500);
	stay(&a, 500);
	turn(&a, flat, 700);
	stay(&a, 3000);
	CHECK(a.raises == 1 && a.lit);

	/* If a key lit the screen there is no raise to take back. Nor after lost samples. */
	a = arm_at(keys, 1);
	stay(&a, 2000);
	a.lit = true;
	turn(&a, steep, 400);
	stay(&a, 1000);
	turn(&a, keys, 400);
	stay(&a, 3000);
	CHECK(a.lit && !a.backs && !a.lowers);
	a = look;
	a.boundary = MOTION_RESET;
	turn(&a, keys, 400);
	stay(&a, 3000);
	CHECK(a.lit && !a.backs);
}

/* An arm that types sways, with the dial in view all the time. */
static void test_typing(void)
{
	static const struct {
		struct pose from, to;
	} sways[] = {
		{ { -12, 0 }, { 14, 0 } }, /* about itself, not far */
		{ { 5, -14 }, { 29, 14 } }, /* farther, but hardly toward the eyes */
	};

	for (unsigned n = 0; n < ARRAY_SIZE(sways) * 2; n++) {
		struct arm a = arm_at(sways[n / 2].from, n & 1 ? 1 : -1);

		stay(&a, 2000);
		for (int i = 0; i < 20; i++) {
			turn(&a, sways[n / 2].to, 300);
			stay(&a, 700);
			turn(&a, sways[n / 2].from, 300);
			stay(&a, 700);
		}
		CHECK_EQ(a.raises, 0);
		CHECK_EQ(a.turns, a.overs);
	}
}

/* Steps and roads shake the reading, also to where a dial in view has it. The arm stays. */
static void test_shocks(void)
{
	static const struct pose still[] = { hanging, typing, { -15, 35 } };

	for (unsigned n = 0; n < ARRAY_SIZE(still) * 2; n++) {
		struct arm a = arm_at(still[n / 2], n & 1 ? 1 : -1);

		a.shock = 700;
		stay(&a, 60000);
		CHECK_EQ(a.raises, 0);
		/* Heels, every half second, 60 ms each */
		a.shock = 0;
		for (int i = 0; i < 100; i++) {
			stay(&a, 440);
			for (int k = 0; k < 3; k++) {
				const struct motion_sample hit = { .x = 300, .y = -900, .z = 1600 };

				a.ms += MOTION_SAMPLE_MS;
				feed(&a, &hit);
			}
		}
		CHECK_EQ(a.raises, 0);
		CHECK_EQ(a.turns, a.overs);
	}
}

/* A dial that is in view already does not come into view when it is knocked away for a moment. */
static void test_knocks(void)
{
	const struct motion_sample hit = { .x = 900, .y = 600, .z = -200 };
	struct arm a = arm_at(reading, 1);

	stay(&a, 2000);
	for (int i = 0; i < 20; i++) {
		stay(&a, 940);
		for (int k = 0; k < 3; k++) {
			a.ms += MOTION_SAMPLE_MS;
			feed(&a, &hit);
		}
	}
	CHECK_EQ(a.raises, 0);
}

/* A turn too small for a look is announced and ends. */
static void test_small_turn(void)
{
	struct arm a = arm_at((struct pose){ 20, 42 }, 1);

	stay(&a, 2000);
	turn(&a, (struct pose){ 20, 15 }, 200);
	stay(&a, 3000);
	CHECK_EQ(a.raises, 0);
	CHECK(a.turns >= 1 && a.turns <= 2);
	CHECK_EQ(a.overs, a.turns);
}

/* An arm that comes by the eyes again and again is at work. Somebody who looks stops there. */
static void test_strokes(void)
{
	struct arm a = arm_at(hanging, 1);

	stay(&a, 2000);
	a.stays_dark = true;
	for (int i = 0; i < 20; i++) {
		turn(&a, reading, 240);
		turn(&a, hanging, 240);
	}
	CHECK(a.raises <= 2);
	a.raises = 0;
	turn(&a, reading, 500);
	stay(&a, 1000);
	CHECK_EQ(a.raises, 1);
}

/* Once for each turn, whatever the screen does then */
static void test_seen(void)
{
	struct arm a = arm_at(hanging, -1);

	a.stays_dark = true;
	stay(&a, 2000);
	turn(&a, reading, 500);
	stay(&a, 3000);
	CHECK_EQ(a.raises, 1);

	/* The arm is still up when the time-out ends the look. Neither that nor reading on, nor the
	 * hand that moves after the sensor paused, is a new one.
	 */
	a = arm_at(hanging, -1);
	stay(&a, 2000);
	turn(&a, reading, 500);
	stay(&a, 2000);
	CHECK(a.lit);
	darken(&a);
	stay(&a, 3000);
	turn(&a, (struct pose){ 25, 10 }, 300);
	stay(&a, 60000);
	CHECK(a.parked);
	turn(&a, reading, 300);
	stay(&a, 1000);
	CHECK(!a.raises && !a.turns);
	/* Turned into view while the screen was lit by a key */
	a = arm_at(hanging, 1);
	a.lit = true;
	stay(&a, 2000);
	turn(&a, reading, 500);
	darken(&a);
	stay(&a, 1000);
	CHECK_EQ(a.raises, 0);
	/* The next look needs the arm to have been away. */
	turn(&a, hanging, 500);
	stay(&a, 300);
	turn(&a, reading, 500);
	stay(&a, 300);
	CHECK_EQ(a.raises, 1);
}

/* The pose from before a pause counts, that from before lost samples does not. */
static void test_gaps(void)
{
	const struct motion_sample up = { .y = -700, .z = 700 };
	struct arm a;

	for (int n = 0; n < 4; n++) {
		a = arm_at(n & 1 ? hanging : typing, n & 2 ? 1 : -1);
		stay(&a, 60000);
		CHECK(a.parked);
		/* The sensor wakes late: the arm is up already. */
		a.pose = reading;
		stay(&a, 500);
		CHECK_EQ(a.raises, 1);
	}
	a = arm_at(hanging, 1);
	stay(&a, 1000);
	a.boundary = MOTION_RESET;
	a.pose = reading;
	stay(&a, 2000);
	CHECK(!a.raises && !a.turns);

	/* Whatever ends the stream ends the turn: lost samples, the setting, a key. */
	for (int n = 0; n < 3; n++) {
		a = arm_at(hanging, 1);
		stay(&a, 1000);
		a.until_turn = true;
		turn(&a, reading, 500);
		CHECK(a.pending);
		a.until_turn = false;
		a.ms += MOTION_SAMPLE_MS;
		if (n == 0)
			a.boundary = MOTION_RESET;
		else if (n == 1)
			a.off = true;
		else
			a.lit = true;
		CHECK_EQ(feed(&a, &up), WRIST_TURN_OVER);
		CHECK(!wrist_following(&a.wrist) || n == 2);
		stay(&a, 500);
		a.off = a.lit = false;
		stay(&a, 2000);
		CHECK(!a.raises && !a.pending);
	}
	/* A turn that stops short of the eyes is over in time, before the sensor pauses. */
	a = arm_at(hanging, 1);
	stay(&a, 1000);
	turn(&a, (struct pose){ 10, 40 }, 500);
	stay(&a, 10000);
	CHECK(a.parked && !a.raises && !a.pending);
	CHECK_EQ(a.turns, a.overs);
}

/* Who sleeps turns over and lays the arm down in many ways. That is no look unless the dial comes
 * well into view and stays. A look at night is found, though later.
 */
static void test_rest(void)
{
	for (int side = -1; side <= 1; side += 2) {
		struct arm day = arm_at((struct pose){ -60, 20 }, side), night = day, risen;
		uint32_t end;

		for (int i = 0; i < 12; i++) {
			stay(&night, 1200000);
			CHECK(night.parked);
			turn(&night, (struct pose){ -60 - 20 * (i & 1), 20 }, 800);
		}
		CHECK_EQ(night.raises, 0);
		/* Up in one go, as from a charger, looks are found as by day from the first on. */
		risen = night;
		raise_awake(&risen.wrist.raise);
		for (int i = 0; i < 3; i++) {
			const struct arm *from = i == 0 ? &day : i == 1 ? &night : &risen;
			bool n = i == 1;
			struct arm a = *from;

			/* laid down with the dial half in view */
			stay(&a, 10000);
			turn(&a, (struct pose){ 25, 35 }, 600);
			stay(&a, 3000);
			CHECK_EQ(a.raises, !n);
			/* or steep, on a forearm that is not level */
			a = *from;
			stay(&a, 10000);
			turn(&a, (struct pose){ 65, 25 }, 600);
			stay(&a, 3000);
			CHECK_EQ(a.raises, !n);
			/* by the eyes for a moment */
			a = *from;
			stay(&a, 10000);
			turn(&a, reading, 600);
			stay(&a, 60);
			a.stays_dark = true;
			turn(&a, a.pose, 20);
			turn(&a, (struct pose){ -60, 20 }, 500);
			CHECK_EQ(a.raises, !n);
			/* a look */
			a = *from;
			stay(&a, 10000);
			turn(&a, reading, 600);
			end = a.ms;
			stay(&a, 1500);
			CHECK_EQ(a.raises, 1);
			CHECK((int32_t)(a.raise_ms - end) <= (n ? 400 : 100));
			/* and one with the eyes ahead, as after an hour at a desk */
			a = *from;
			turn(&a, keys, 600);
			stay(&a, 10000);
			turn(&a, steep, 500);
			end = a.ms;
			stay(&a, 1500);
			CHECK_EQ(a.raises, 1);
			CHECK((int32_t)(a.raise_ms - end) <= (n ? 400 : 100));
		}
		/* The turn that dropped the hand on the keys runs out while the dial stays. The
		 * raise is told ahead all the same.
		 */
		for (uint32_t ms = 100; ms <= 500; ms += 40) {
			struct arm a = night;

			stay(&a, 10000);
			turn(&a, (struct pose){ 12, 0 }, 300);
			turn(&a, keys, 200);
			stay(&a, ms);
			CHECK_EQ(a.raises, 0);
			turn(&a, steep, 300);
			stay(&a, 1500);
			CHECK_EQ(a.raises, 1);
			CHECK_EQ(a.turns, a.overs + 1);
		}
		/* Up and about for a while, it is day again. */
		for (int i = 0; i < 600; i++) {
			turn(&night, (struct pose){ -40, 60 }, 500);
			turn(&night, (struct pose){ -60, 20 }, 500);
		}
		stay(&night, 2000);
		darken(&night);
		turn(&night, reading, 600);
		end = night.ms;
		stay(&night, 1500);
		CHECK_EQ(night.raises, 1);
		CHECK((int32_t)(night.raise_ms - end) <= 100);
	}
}

/* The rule keeps the last samples and poses in rings. The same raise has to be found in the same
 * way wherever these are: from the first sample on, and over each wrap of their counters. The
 * one counts samples, the other every fourth, both to 256.
 */
static void test_phases(void)
{
	struct arm still = arm_at(hanging, 1);
	uint32_t delay = 0;

	for (unsigned n = 0; n < 2 * 4 * 256; n++) {
		uint32_t moved = still.wrist.raise.moved;
		struct arm a;

		/* The sensor must not pause here, or the counters stood still. */
		still.idle = (struct motion_idle){ 0 };
		stay(&still, MOTION_SAMPLE_MS);
		/* An arm at rest does not turn. */
		CHECK(!n || still.wrist.raise.moved <= moved);
		a = still;
		a.noise = 1;
		turn(&a, reading, 500);
		stay(&a, 500);
		CHECK_EQ(a.raises, 1);
		if (!n)
			delay = a.raise_ms - still.ms;
		CHECK_EQ(a.raise_ms - still.ms, delay);
	}
}

void test_raise(void)
{
	test_looks();
	test_no_looks();
	test_down();
	test_keys();
	test_back();
	test_back_again();
	test_typing();
	test_shocks();
	test_knocks();
	test_small_turn();
	test_strokes();
	test_seen();
	test_gaps();
	test_rest();
	test_phases();
}

static uint32_t raised_ms;
static unsigned raised;

static void on_raise(const struct dc_topic *topic, const void *payload, void *user)
{
	raised_ms = ((const struct dc_health_raise *)payload)->at_ms;
	raised++;
}

static void kick(void *user)
{
}

static unsigned turns, overs, late;

static void on_turn(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_health_turn *turn = payload;

	/* A turn after its raise, or two of a kind, would leave the panel in the wrong state */
	late += turn->over ? turns != overs + 1 : turns != overs || raised != 0;
	turns += !turn->over;
	overs += turn->over;
}

/* The sensor gives its samples in batches of any size. That changes when a raise is told, not
 * when it was.
 */
void test_raise_batches(void)
{
	static const uint8_t sizes[] = { 1, 3, 4, 10, 25, 32 };
	static struct motion_sample samples[200];
	const struct dc_power_profile profile = { .wrist = 1 };
	const struct dc_system_screen screen = { .state = DC_SCREEN_OFF };
	struct arm a = arm_at(hanging, 1);
	dc_exec_t exec = dc_exec_create(kick, NULL);
	dc_sub_t sub = dc_subscribe(&dc_health_raise, exec, on_raise, NULL);
	uint32_t start = 10000000, at = 0;

	CHECK(exec && sub);
	dc_exec_run(exec);
	CHECK(dc_publish(&dc_power_profile, &profile, sizeof(profile)) == DC_OK);
	CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
	for (unsigned i = 0; i < ARRAY_SIZE(samples); i++) {
		unsigned part = CLAMP((int)i - 100, 0, 25);

		samples[i] = reading_of(&a, 45.0f * part / 25, 85 - 80.0f * part / 25);
	}
	for (unsigned n = 0; n < ARRAY_SIZE(sizes); n++, start += 60000) {
		raised = 0;
		for (unsigned i = 0; i < ARRAY_SIZE(samples); i += sizes[n])
			motion_consume(samples + i, MIN(sizes[n], ARRAY_SIZE(samples) - i),
				       start + i * MOTION_SAMPLE_MS,
				       i ? MOTION_CONTINUE : MOTION_RESET);
		dc_exec_run(exec);
		CHECK_EQ(raised, 1);
		if (!n)
			at = raised_ms - start;
		CHECK_EQ(raised_ms - start, at);
	}
	CHECK(at > 2000 && at < 2700);
	dc_unsubscribe(sub);
	CHECK(dc_exec_delete(exec) == DC_OK);
}

/* After an hour on the charger the first look is told as soon as by day if the watch has just left
 * it, else as that of somebody who rests: still on it, with no word of it, or off it for an hour.
 */
void test_raise_worn(void)
{
	static const enum dc_supply after[] = { DC_SUPPLY_EXTERNAL, DC_SUPPLY_UNKNOWN,
						DC_SUPPLY_BATTERY, DC_SUPPLY_BATTERY };
	static struct motion_sample samples[200];
	const struct dc_power_profile profile = { .wrist = 1 };
	const struct dc_system_screen screen = { .state = DC_SCREEN_OFF };
	struct dc_power_battery battery = { .percent = 100, .supply = DC_SUPPLY_EXTERNAL };
	struct arm a = arm_at(flat, 1);
	dc_exec_t exec = dc_exec_create(kick, NULL);
	dc_sub_t sub = dc_subscribe(&dc_health_raise, exec, on_raise, NULL);
	uint32_t start = 20000000, told[ARRAY_SIZE(after)];

	CHECK(exec && sub);
	dc_exec_run(exec);
	CHECK(dc_publish(&dc_power_profile, &profile, sizeof(profile)) == DC_OK);
	CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
	for (unsigned i = 0; i < ARRAY_SIZE(samples); i++) {
		unsigned part = CLAMP((int)i - 100, 0, 25);

		samples[i] = reading_of(&a, -60 + 105.0f * part / 25, 5);
	}
	for (unsigned n = 0; n < ARRAY_SIZE(after); n++, start += 3600000) {
		battery.supply = n == 3 ? DC_SUPPLY_BATTERY : DC_SUPPLY_EXTERNAL;
		CHECK(dc_publish(&dc_power_battery, &battery, sizeof(battery)) == DC_OK);
		motion_consume(samples, 10, start, n ? MOTION_RESUME : MOTION_RESET);
		start += 3600000;
		raised = 0;
		for (unsigned i = 0; i < ARRAY_SIZE(samples); i += 10) {
			motion_consume(samples + i, 10, start + i * MOTION_SAMPLE_MS,
				       i ? MOTION_CONTINUE : MOTION_RESUME);
			/* The supply is told a moment after the watch has moved. */
			battery.supply = after[n];
			CHECK(dc_publish(&dc_power_battery, &battery, sizeof(battery)) == DC_OK);
		}
		dc_exec_run(exec);
		CHECK_EQ(raised, 1);
		told[n] = raised_ms - start;
	}
	CHECK(told[0] == told[1] && told[0] == told[3]);
	CHECK(told[0] - told[2] >= 360 && told[0] - told[2] <= 440);
	dc_unsubscribe(sub);
	CHECK(dc_exec_delete(exec) == DC_OK);
}

static struct dc_health_lower downs[4];
static unsigned lowerings;

static void on_lower(const struct dc_topic *topic, const void *payload, void *user)
{
	if (lowerings < ARRAY_SIZE(downs))
		downs[lowerings] = *(const struct dc_health_lower *)payload;
	lowerings++;
}

/* A hand put back is told as that, with the time it is back since, and taken back when it comes up
 * again before the screen went dark.
 */
void test_back_events(void)
{
	static struct motion_sample samples[300];
	const struct dc_power_profile profile = { .wrist = 1 };
	struct dc_system_screen screen = { .state = DC_SCREEN_OFF };
	struct arm a = arm_at(keys, 1);
	dc_exec_t exec = dc_exec_create(kick, NULL);
	dc_sub_t raise = dc_subscribe(&dc_health_raise, exec, on_raise, NULL);
	dc_sub_t lower = dc_subscribe(&dc_health_lower, exec, on_lower, NULL);
	const uint32_t start = 30000000;

	CHECK(exec && raise && lower);
	motion_forget();
	dc_exec_run(exec);
	raised = 0;
	CHECK(dc_publish(&dc_power_profile, &profile, sizeof(profile)) == DC_OK);
	CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
	for (int i = 0; i < (int)ARRAY_SIZE(samples); i++) {
		/* up in half a second, down from 3.6 s on, up again from 4.3 s on */
		int part = i < 180 ? MIN(MAX(i - 100, 0), 25) :
				     MAX(MAX(205 - i, 0), MIN(i - 215, 25));

		samples[i] = reading_of(&a, 65.0f * part / 25, 3);
	}
	for (unsigned i = 0; i < ARRAY_SIZE(samples); i += 10) {
		motion_consume(samples + i, 10, start + i * MOTION_SAMPLE_MS,
			       i ? MOTION_CONTINUE : MOTION_RESET);
		dc_exec_run(exec);
		if (raised && screen.state == DC_SCREEN_OFF) {
			screen.state = DC_SCREEN_ON;
			CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
		}
	}
	CHECK_EQ(raised, 1);
	CHECK_EQ(lowerings, 2);
	CHECK(downs[0].put_back && !downs[0].cancel);
	CHECK_EQ(downs[0].at_ms - downs[0].since_ms, 300);
	CHECK(downs[0].at_ms - start > 4000 && downs[0].at_ms - start < 4400);
	CHECK(downs[1].cancel && downs[1].at_ms == downs[0].at_ms);
	dc_unsubscribe(raise);
	dc_unsubscribe(lower);
	CHECK(dc_exec_delete(exec) == DC_OK);
}

/* An arm that comes up by a part of the way, and goes down again at once or after a while. However
 * far it gets and however the samples come, each turn that is told has one end, a raise or its own.
 */
void test_turn_events(void)
{
	static const uint8_t sizes[] = { 1, 4, 10, 32 };
	static struct motion_sample samples[160];
	const struct dc_power_profile off = { .wrist = 0 };
	struct arm a = arm_at(hanging, 1);
	dc_exec_t exec = dc_exec_create(kick, NULL);
	dc_sub_t raise = dc_subscribe(&dc_health_raise, exec, on_raise, NULL);
	dc_sub_t turn = dc_subscribe(&dc_health_turn, exec, on_turn, NULL);
	unsigned nothing = 0, followed = 0;
	uint32_t start = 20000000;

	CHECK(exec && raise && turn);
	/* The rest before this, after which a look takes longer, was somebody else's */
	motion_forget();
	dc_exec_run(exec);
	late = 0;
	for (unsigned n = 0; n < ARRAY_SIZE(sizes); n++) {
		for (int top = 20; top <= 100; top += 2, start += 4000) {
			raised = turns = overs = 0;
			/* 0.25 s for the whole way up. Every other time it stays there */
			for (int i = 0; i < (int)ARRAY_SIZE(samples); i++) {
				int up = (i - 100) * 8, down = 2 * top - up + (top & 2) * 60;
				int part = CLAMP(MIN(up, down), 0, top);

				samples[i] = reading_of(&a, 0.45f * part, 85 - 0.8f * part);
			}
			for (unsigned i = 0; i < ARRAY_SIZE(samples); i += sizes[n]) {
				motion_consume(samples + i, MIN(sizes[n], ARRAY_SIZE(samples) - i),
					       start + i * MOTION_SAMPLE_MS,
					       i ? MOTION_CONTINUE : MOTION_RESET);
				dc_exec_run(exec);
			}
			CHECK(raised <= 1 && turns <= overs + raised);
			CHECK_EQ(late, 0);
			nothing += overs;
			followed += turns != overs;
		}
	}
	CHECK(nothing > 0 && followed > 0);

	/* Gestures are switched off during a turn */
	raised = turns = overs = 0;
	for (unsigned i = 0; i < ARRAY_SIZE(samples) && !turns; i++) {
		motion_consume(samples + i, 1, start + i * MOTION_SAMPLE_MS,
			       i ? MOTION_CONTINUE : MOTION_RESET);
		dc_exec_run(exec);
	}
	CHECK_EQ(turns, 1);
	CHECK(dc_publish(&dc_power_profile, &off, sizeof(off)) == DC_OK);
	motion_consume(samples, 1, start + 60000, MOTION_CONTINUE);
	dc_exec_run(exec);
	CHECK(overs == 1 && raised == 0);
	dc_unsubscribe(raise);
	dc_unsubscribe(turn);
	CHECK(dc_exec_delete(exec) == DC_OK);
}
