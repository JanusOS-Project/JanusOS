// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What health/pulse.h promises, and what a heart rate may never be: the rhythm of the steps, that
 * of a light with no skin in it, or an old one.
 */
#include "pulse_test.h"

#include "made.h"
#include "../common/check.h"

#include <stdlib.h>

/* What came of some seconds */
struct run {
	unsigned seconds, sure, wrong, moving;
	/* The sum of how sure it was */
	unsigned trust;
	/* Of all that were sure, from the heart; and after how many seconds the first of them
	 * came */
	int furthest;
	unsigned first;
	struct pulse_rate last;
};

/* Every rate there ever is goes through here */
static struct pulse_rate feed(const struct pulse_second *s)
{
	struct pulse_rate r = pulse_feed(s);

	CHECK(r.confidence <= 100);
	CHECK(r.moving <= 1);
	if (r.bpm == 0)
		CHECK_EQ(r.confidence, 0);
	else
		CHECK(r.bpm >= PULSE_BPM_MIN && r.bpm <= PULSE_BPM_MAX);
	return r;
}

/* So many seconds more. Wrong is more than near beats a minute from the heart */
static struct run go(struct made *m, unsigned seconds, int near)
{
	struct run run = { .seconds = seconds };
	struct pulse_second s;

	for (unsigned i = 0; i < seconds; i++) {
		int off;

		made_second(m, &s);
		run.last = feed(&s);
		run.moving += run.last.moving;
		run.trust += run.last.confidence;
		if (run.last.confidence < PULSE_SURE)
			continue;
		if (run.sure++ == 0)
			run.first = i + 1;
		off = abs(run.last.bpm - made_heart(m));
		run.furthest = off > run.furthest ? off : run.furthest;
		run.wrong += off > near;
	}
	return run;
}

static struct run begin(struct made *m, unsigned seconds, int near)
{
	pulse_begin();
	return go(m, seconds, near);
}

/* ---------------------------------------------------------------- an arm at rest */

static void test_rest(void)
{
	/* Slower ones are for test_slow(), as breathing has its harmonics there */
	for (int bpm = 45; bpm <= 205; bpm += 5) {
		struct made m = made_rest(bpm);
		struct run r = begin(&m, 60, 4);

		if (r.wrong != 0 || r.first > 10 || r.first == 0 || r.sure < 50)
			printf("  %d beats: first %u, sure %u, wrong %u, off by %d\n", bpm, r.first,
			       r.sure, r.wrong, r.furthest);
		CHECK_EQ(r.wrong, 0);
		CHECK(r.first > 0 && r.first <= 10);
		CHECK(r.sure >= 50);
		CHECK_EQ(r.moving, 0);
		CHECK(abs(r.last.bpm - bpm) <= 2);
	}
}

static void test_slow(void)
{
	struct made m = made_rest(38);
	struct run r;

	m.breathing = 20;
	r = begin(&m, 60, 4);
	CHECK_EQ(r.wrong, 0);
	CHECK(r.sure >= 50);
}

/* Nothing outside of the limits, however clear it is. What is twice as slow is not it either */
static void test_limits(void)
{
	static const int rates[] = { 15, 22, 28, 230, 260, 300, 380 };

	for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		struct made m = made_rest(rates[i]);
		struct run r;

		m.breathing = 0;
		m.second = 10;
		r = begin(&m, 60, 5);
		if (r.sure != 0)
			printf("  %d beats: sure %u, last %u\n", rates[i], r.sure, r.last.bpm);
		CHECK_EQ(r.sure, 0);
	}
}

/* A pulse with a strong second wave is not twice as fast, and one without it not half as fast */
static void test_harmonics(void)
{
	static const int rates[] = { 50, 65, 80, 95, 110, 140, 180 };

	for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		for (int second = 0; second <= 45; second += 15) {
			struct made m = made_rest(rates[i]);
			struct run r;

			m.second = second;
			r = begin(&m, 40, 5);
			if (r.wrong != 0 || r.sure < 25)
				printf("  %d beats, %d %% in the second: sure %u, wrong %u, "
				       "last %u\n",
				       rates[i], second, r.sure, r.wrong, r.last.bpm);
			CHECK_EQ(r.wrong, 0);
			CHECK(r.sure >= 25);
		}
	}
}

/* Breathing moves the light more than the heart does, and its harmonics are no heart */
static void test_breathing(void)
{
	struct made m = made_rest(64);
	struct run r;

	m.breathing = 250;
	r = begin(&m, 90, 5);
	CHECK_EQ(r.wrong, 0);
	CHECK(r.sure >= 60);
	/* Its harmonics are at the heart's rate, too, and then twice the rate is not it either */
	for (int breaths = 1200; breaths <= 2000; breaths += 400) {
		for (int bpm = 55; bpm <= 75; bpm += 10) {
			struct made deep = made_rest(bpm);

			deep.breathing = 200;
			deep.breaths = breaths;
			r = begin(&deep, 60, 5);
			if (r.wrong > 2 || r.sure < 50)
				printf("  %d beats, %d breaths: sure %u, wrong %u, last %u\n", bpm,
				       breaths / 100, r.sure, r.wrong, r.last.bpm);
			CHECK(r.wrong <= 2);
			CHECK(r.sure >= 50);
		}
	}
	for (int breaths = 1000; breaths <= 3000; breaths += 250) {
		struct made of = made_rest(60);

		of.pulse = 0;
		of.breathing = 200;
		of.breaths = breaths;
		r = begin(&of, 90, 0);
		CHECK_EQ(r.sure, 0);
	}
}

/* A heart gets faster and slower, and is followed */
static void test_ramps(void)
{
	struct made m = made_rest(70);
	struct run r = begin(&m, 20, 4);

	CHECK_EQ(r.wrong, 0);
	m.faster = 100;
	r = go(&m, 90, 7);
	CHECK_EQ(r.wrong, 0);
	CHECK(r.sure >= 75);
	m.faster = -100;
	r = go(&m, 80, 9);
	CHECK_EQ(r.wrong, 0);
	CHECK(r.sure >= 60);
	m.faster = 0;
	r = go(&m, 20, 9);
	CHECK(abs(r.last.bpm - m.bpm / 100) <= 2);
}

/* Beats that come as they like have a rate too, but it is less sure */
static void test_uneven(void)
{
	struct made even = made_rest(80), m = made_rest(80);
	struct run r, steady = begin(&even, 60, 5);

	m.uneven = 15;
	r = begin(&m, 300, 7);
	CHECK_EQ(r.wrong, 0);
	m.uneven = 30;
	r = begin(&m, 300, 15);
	CHECK(r.wrong <= 5);
	CHECK(r.trust / r.seconds + 3 < steady.trust / steady.seconds);
}

/* It is surer of what it sees better, and is never just as sure of everything */
static void test_confidence(void)
{
	static const int noise[] = { 2, 20, 40, 60, 90, 130 };
	unsigned before = 101 * 60, sum = 0;

	for (unsigned i = 0; i < sizeof(noise) / sizeof(noise[0]); i++) {
		struct made m = made_rest(72);
		struct pulse_second s;

		m.noise = noise[i];
		pulse_begin();
		sum = 0;
		for (unsigned n = 0; n < 70; n++) {
			made_second(&m, &s);
			sum += n >= 10 ? feed(&s).confidence : feed(&s).confidence * 0;
		}
		if (i == 0)
			CHECK(sum >= 95 * 60);
		if (sum > before)
			printf("  noise %d: %u of 60, and %u with less\n", noise[i], sum, before);
		CHECK(sum <= before + 60);
		before = sum;
	}
	CHECK(sum < 30 * 60);
}

/* ---------------------------------------------------------------- an arm that moves */

/* The steps alone are no heart, whatever their rate, however softly one walks, and wherever they
 * are in the light */
static void test_steps_alone(void)
{
	for (int steps = 80; steps <= 190; steps += 10) {
		for (int swing = 0; swing <= 100; swing += 50) {
			struct made m = made_rest(60);
			struct run r;

			m.pulse = 0;
			m.steps = steps * 100;
			m.shake = steps % 20 == 0 ? 200 : 600;
			m.stepping = 300;
			m.swing = swing;
			r = begin(&m, 60, 0);
			if (r.sure != 0)
				printf("  %d steps, %d %% swing: sure %u, last %u\n", steps, swing,
				       r.sure, r.last.bpm);
			CHECK_EQ(r.sure, 0);
			CHECK(r.moving >= 55);
		}
	}
}

/* Away from the steps the heart is seen beside them, though they move the light more */
static void test_walk(void)
{
	struct made m = made_rest(84);
	struct run r = begin(&m, 20, 4);

	CHECK_EQ(r.wrong, 0);
	m.steps = 11000;
	m.shake = 500;
	m.stepping = 250;
	r = go(&m, 120, 6);
	CHECK_EQ(r.wrong, 0);
	CHECK(r.sure >= 80);
	CHECK(r.moving >= 110);
	/* And when the walk ends it is at rest again */
	m.steps = m.shake = m.stepping = 0;
	go(&m, 10, 6);
	r = go(&m, 20, 6);
	CHECK_EQ(r.wrong, 0);
	CHECK_EQ(r.sure, 20);
	CHECK_EQ(r.moving, 0);
}

/*
 * Steps of the same rate as the heart, of half and of twice that hide it. What was known is given
 * for a little while and then not at all, and never is there another one in its place.
 */
static void test_hidden(void)
{
	static const int steps[] = { 9000, 18000, 10800 };
	static const int hearts[] = { 90, 90, 108 };

	for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
		struct made m = made_rest(hearts[i]);
		struct run r = begin(&m, 20, 4);

		CHECK_EQ(r.wrong, 0);
		m.steps = steps[i];
		m.shake = 700;
		m.stepping = 400;
		r = go(&m, 60, 8);
		CHECK_EQ(r.wrong, 0);
		/* Unknown while they last, if it is not known from before */
		pulse_begin();
		r = go(&m, 60, 8);
		CHECK_EQ(r.wrong, 0);
	}
}

/* A walk begins, and the heart gets faster while it goes over its steps' rate */
static void test_through_the_steps(void)
{
	struct made m = made_rest(80);
	struct run r = begin(&m, 20, 4);

	m.steps = 11000;
	m.shake = 500;
	m.stepping = 250;
	m.faster = 50;
	r = go(&m, 100, 9);
	m.faster = 0;
	CHECK(r.wrong <= 3);
	r = go(&m, 40, 6);
	CHECK_EQ(r.wrong, 0);
	CHECK(r.sure >= 20);
	CHECK(abs(r.last.bpm - 130) <= 4);
}

/* An arm waves for some seconds now and then, and what it does to the light is no heart */
static void test_bursts(void)
{
	struct made m = made_rest(76);
	struct run r = begin(&m, 20, 4), still = { 0 };
	unsigned wrong = 0, sure = 0;

	CHECK_EQ(r.wrong, 0);
	for (unsigned i = 0; i < 12; i++) {
		m.waving = 1200;
		m.waved = 600;
		r = go(&m, 3 + i % 4, 8);
		wrong += r.wrong;
		m.waving = m.waved = 0;
		r = go(&m, 12, 8);
		wrong += r.wrong;
		still = go(&m, 10, 5);
		wrong += still.wrong;
		sure += still.sure;
	}
	CHECK_EQ(wrong, 0);
	CHECK(sure >= 100);
}

/* Turning an arm slowly is no exertion, and lying still none either */
static void test_moving(void)
{
	struct pulse_second s;
	struct made m = made_rest(70);

	pulse_begin();
	for (unsigned i = 0; i < 40; i++) {
		made_second(&m, &s);
		for (unsigned n = 0; n < PULSE_MOTION_HZ; n++)
			s.motion[n].x =
				(int16_t)(s.motion[n].x + (int)(i * PULSE_MOTION_HZ + n) / 2);
		CHECK_EQ(feed(&s).moving, 0);
	}
	m.shake = 800;
	m.steps = 10000;
	CHECK(go(&m, 20, 255).moving >= 17);
}

/* ---------------------------------------------------------------- readings that there are not */

/* Wherever they are, the rate is the same */
static void test_missing(void)
{
	for (unsigned a = 0; a < PULSE_HZ; a++) {
		struct made m = made_rest(67 + 3 * (int)a);
		struct run r;

		m.missing = 1U << a | 1U << (a * 7 + 3) % PULSE_HZ;
		r = begin(&m, 30, 4);
		if (r.wrong != 0 || r.sure < 20)
			printf("  missing %x: sure %u, wrong %u\n", (unsigned)m.missing, r.sure,
			       r.wrong);
		CHECK_EQ(r.wrong, 0);
		CHECK(r.sure >= 20);
	}
	/* Others each second, side by side, and as many as ten of them */
	for (unsigned many = 1; many <= 10; many += 3) {
		struct made m = made_rest(88);
		struct pulse_second s;
		unsigned sure = 0;

		pulse_begin();
		for (unsigned i = 0; i < 60; i++) {
			struct pulse_rate r;

			m.missing = 0;
			for (unsigned n = 0; n < many; n++)
				m.missing |= 1U << made_random(&m, PULSE_HZ);
			made_second(&m, &s);
			r = feed(&s);
			if (r.confidence < PULSE_SURE)
				continue;
			sure++;
			CHECK(abs(r.bpm - 88) <= 6);
		}
		CHECK(sure >= (many <= 4 ? 45 : 20));
	}
}

/* A second without light has no rate, and after it there must be a few with light again */
static void test_none(void)
{
	struct made m = made_rest(72);
	struct run r = begin(&m, 20, 4);
	uint32_t usual = m.missing;

	CHECK(r.last.confidence >= 90);
	m.missing = UINT32_MAX;
	for (unsigned i = 0; i < 20; i++) {
		r = go(&m, 1, 0);
		CHECK_EQ(r.last.bpm, 0);
		CHECK_EQ(r.last.confidence, 0);
	}
	m.missing = usual;
	r = go(&m, 20, 4);
	CHECK(r.first >= 4 && r.first <= 10);
	CHECK_EQ(r.wrong, 0);
	/* Nothing at all from the start, and a movement does not change that */
	m.missing = UINT32_MAX;
	m.shake = 500;
	m.steps = 10000;
	CHECK_EQ(begin(&m, 30, 0).sure, 0);
}

/* ---------------------------------------------------------------- the lamp and the strap */

/* The lamp gets stronger or weaker between two seconds, and the rate stays */
static void test_lamp(void)
{
	static const int light[] = { 12000, 6000, 20000, 45000, 9000, 3000, 12000 };
	struct made m = made_rest(69);
	struct run r = begin(&m, 15, 4);

	for (unsigned i = 0; i < sizeof(light) / sizeof(light[0]); i++) {
		m.light = light[i];
		for (unsigned n = 0; n < 7; n++) {
			r = go(&m, 1, 4);
			CHECK_EQ(r.wrong, 0);
			CHECK_EQ(r.sure, 1);
		}
	}
	/* A reading beside the step may be missing */
	m.missing = 1U | 1U << (PULSE_HZ - 1);
	m.light = 24000;
	r = go(&m, 20, 4);
	CHECK_EQ(r.wrong, 0);
	CHECK(r.sure >= 15);
}

/*
 * A strap that is loose: the watch slides, there is less or more pulse in the light, and it moves
 * with the arm though the arm moves little. Now and then that hides the pulse and leaves its
 * harmonic, and no more often than this.
 */
static void test_loose(void)
{
	unsigned wrong = 0, sure = 0;

	for (unsigned wearer = 0; wearer < 10; wearer++) {
		struct made m = made_rest(60 + 7 * (int)wearer);

		m.seed += wearer;
		pulse_begin();
		for (unsigned i = 0; i < 20; i++) {
			struct run r;

			m.light = 8000 + (int)made_random(&m, 9000);
			m.pulse = 10 + (int)made_random(&m, 90);
			m.waving = (int)made_random(&m, 300);
			m.waved = (int)made_random(&m, 100);
			r = go(&m, 1 + made_random(&m, 6), 8);
			wrong += r.wrong;
			sure += r.sure;
		}
	}
	if (wrong * 10 > sure)
		printf("  loose: sure %u, wrong %u\n", sure, wrong);
	CHECK(sure >= 400);
	CHECK(wrong * 10 <= sure);
}

/* A twentieth of what most people's pulse moves the light by: hardly more than the noise of one
 * reading */
static void test_faint(void)
{
	static const int rates[] = { 52, 68, 85, 104, 126, 150 };

	for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		struct made m = made_rest(rates[i]);
		struct run r;

		m.light = 5600;
		m.noise = 1;
		m.pulse = 5;
		m.breathing = 10;
		r = begin(&m, 120, 5);
		if (r.wrong != 0 || r.sure < 80)
			printf("  faint, %d beats: first %u, sure %u, wrong %u\n", rates[i],
			       r.first, r.sure, r.wrong);
		CHECK_EQ(r.wrong, 0);
		CHECK(r.sure >= 80);
	}
}

/* A hand that does something for a second now and then hides the pulse for that second alone */
static void test_now_and_then(void)
{
	static const int rates[] = { 60, 75, 92 };

	for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		struct made m = made_rest(rates[i]);
		struct run r = { 0 };
		unsigned sure = 0, wrong = 0;

		m.pulse = 20;
		m.breathing = 10;
		pulse_begin();
		for (unsigned n = 0; n < 20; n++) {
			r = go(&m, 5, 5);
			sure += r.sure;
			wrong += r.wrong;
			m.waving = 300;
			m.waved = 200;
			r = go(&m, 1, 5);
			sure += r.sure;
			wrong += r.wrong;
			m.waving = m.waved = 0;
		}
		if (wrong != 0 || sure < 90)
			printf("  now and then, %d beats: sure %u, wrong %u\n", rates[i], sure,
			       wrong);
		CHECK_EQ(wrong, 0);
		CHECK(sure >= 90);
	}
}

/* Seconds until it is sure of the pulse, and how many it is sure of something else before */
static unsigned until_sure(struct made *m, unsigned *wrong)
{
	struct pulse_second s;

	for (unsigned n = 1; n <= 60; n++) {
		struct pulse_rate r;

		made_second(m, &s);
		r = feed(&s);
		if (r.confidence < PULSE_SURE)
			continue;
		if (abs(r.bpm - made_heart(m)) <= 5)
			return n;
		++*wrong;
	}
	return 99;
}

/* As weak as a watch may have it, 1 / 10000 of the light for each of pulse */
static struct made made_weak(int bpm, int pulse)
{
	struct made m = made_rest(bpm);

	m.light = 5600;
	m.noise = 1;
	m.pulse = pulse;
	m.breathing = 10;
	return m;
}

/* Who looks at the watch waits: for the first rate, and for the next once the hand is laid down */
static void test_soon(void)
{
	static const unsigned moves[] = { 1, 4, 8 };
	unsigned first = 0, again = 0, wrong = 0, hearts = 0;

	for (int rate = 56; rate <= 120; rate += 4) {
		struct made m = made_weak(rate, 6);

		hearts++;
		pulse_begin();
		first += until_sure(&m, &wrong);
		for (unsigned i = 0; i < sizeof(moves) / sizeof(moves[0]); i++) {
			m = made_weak(rate, 4);
			begin(&m, 25, 5);
			m.waving = 300;
			m.waved = 60;
			go(&m, moves[i], 5);
			m.waving = m.waved = 0;
			again += until_sure(&m, &wrong);
		}
	}
	if (wrong != 0 || first > 5 * hearts || again > 36 * hearts)
		printf("  soon: of %u hearts, first after %u s, again after %u s, wrong %u\n",
		       hearts, first, again, wrong);
	CHECK(first <= 5 * hearts);
	CHECK(again <= 36 * hearts);
	CHECK_EQ(wrong, 0);
}

/* A heart that gets faster or slower is not some seconds ago */
static void test_now(void)
{
	static const int rates[] = { 65, 80, 95 };
	unsigned late = 0, seconds = 0;

	for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]) * 2; i++) {
		struct made m = made_weak(rates[i / 2], 10);
		struct pulse_second s;

		begin(&m, 20, 5);
		m.faster = i % 2 ? -75 : 75;
		for (unsigned n = 0; n < 20; n++) {
			int now;

			made_second(&m, &s);
			now = feed(&s).bpm * 100;
			late += n < 5 ? 0 : (unsigned)abs(now - m.bpm);
			seconds += n >= 5;
		}
	}
	/* In hundredths of a beat a minute, of which it makes 75 in a second */
	if (late > 300 * seconds)
		printf("  now: %u off in the mean\n", late / seconds);
	CHECK(late <= 300 * seconds);
}

/* An arm that sinks or turns lets the light drift by much more than a pulse moves it */
static void test_drifting(void)
{
	static const int rates[] = { 75, 92, 110 };

	for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		struct made m = made_weak(rates[i], 6);
		struct run r;

		m.breaths = 500;
		m.breathing = 300;
		r = begin(&m, 120, 5);
		if (r.wrong != 0 || r.sure < 105)
			printf("  drifting, %d beats: first %u, sure %u, wrong %u\n", rates[i],
			       r.first, r.sure, r.wrong);
		CHECK_EQ(r.wrong, 0);
		CHECK(r.sure >= 105);
	}
}

/* ---------------------------------------------------------------- light without a pulse */

enum nothing {
	CONSTANT,
	NOISE,
	WIDE_NOISE,
	MAINS_50, /* 100 Hz, which 25 readings a second fold down to next to nothing */
	MAINS_60, /* and 120 Hz to 5 */
	DRIFT,
	LAMP_STEPS,
	FULL,
	DARK,
	NOTHINGS,
};

/* A second of it. state is its own */
static void nothing(enum nothing what, struct made *m, uint32_t *state, struct pulse_second *s)
{
	made_second(m, s);
	for (unsigned i = 0; i < PULSE_HZ; i++) {
		int light = 9000 + (int)made_random(m, 7) - 3;

		switch (what) {
		case CONSTANT:
			light = 9000;
			break;
		case NOISE:
			break;
		case WIDE_NOISE:
			light += (int)made_random(m, 400) + (int)made_random(m, 400);
			break;
		case MAINS_50:
			/* The mains are off by a tenth of a Hz at most: a slow swing, here of 2
			 * % */
			*state += (uint32_t)((1ULL << 32) / 25 / 1000 * (60 + i));
			light += (int)((*state >> 31 != 0 ? ~*state : *state) >> 23) - 128;
			break;
		case MAINS_60:
			*state += (1U << 31) / 5 * 2 + 300000;
			light += (int)((*state >> 31 != 0 ? ~*state : *state) >> 23) - 128;
			break;
		case DRIFT:
			*state += made_random(m, 41);
			light += (int)*state - (int)made_random(m, 3);
			*state -= *state > 20 ? 20 : 0;
			break;
		case LAMP_STEPS:
			if (i == 0)
				*state = made_random(m, 9000);
			light += (int)*state;
			break;
		case FULL:
			light = PULSE_MISSING - 1;
			break;
		default:
			light = (int)made_random(m, 2);
			break;
		}
		if (s->light[i] != PULSE_MISSING)
			s->light[i] = (uint16_t)light;
	}
}

/* Light that drifts has something of every rhythm, and for some seconds more of one */
static void test_no_pulse(void)
{
	for (int what = 0; what < NOTHINGS; what++) {
		for (int moves = 0; moves < 2; moves++) {
			struct made m = made_rest(60);
			struct pulse_second s;
			uint32_t state = 0;
			unsigned sure = 0;

			m.waving = moves != 0 ? 700 : 0;
			pulse_begin();
			for (unsigned i = 0; i < 400; i++) {
				nothing((enum nothing)what, &m, &state, &s);
				sure += feed(&s).confidence >= PULSE_SURE;
			}
			if (sure > (what == DRIFT ? 16 : 0))
				printf("  no pulse %d, moving %d: sure %u\n", what, moves, sure);
			CHECK(sure <= (what == DRIFT ? 16 : 0));
		}
	}
}

/* For how many of 300 seconds a rate is given after the pulse gave way to this */
static unsigned outlives(enum nothing what, uint32_t seed)
{
	struct made m = made_rest(72);
	struct pulse_second s;
	uint32_t state = 0;
	unsigned sure = 0;

	m.seed += seed;
	CHECK(begin(&m, 60, 4).last.confidence >= 90);
	for (unsigned i = 0; i < 300; i++) {
		nothing(what, &m, &state, &s);
		sure += feed(&s).confidence >= PULSE_SURE;
	}
	return sure;
}

/*
 * The heart is gone from the light. So is its rate, once it is out of the eight seconds looked at
 * and was not seen for four. In noise there is now and then a little of every rate, so that it may
 * come back for some seconds.
 */
static void test_gone(void)
{
	for (int what = 0; what < NOTHINGS; what++) {
		unsigned most = what == NOISE || what == WIDE_NOISE || what == DRIFT ? 60 : 12;
		unsigned sure = outlives((enum nothing)what, 0);

		if (sure > most)
			printf("  no pulse %d: an old rate for %u s\n", what, sure);
		CHECK(sure <= most);
	}
	for (uint32_t seed = 1; seed <= 20; seed++) {
		unsigned sure = outlives(DRIFT, seed * 7919);

		if (sure > 60)
			printf("  drift %u: an old rate for %u s\n", (unsigned)seed, sure);
		CHECK(sure <= 60);
	}
}

/* A heart that is another one now is found again, without beginning anew */
static void test_another(void)
{
	struct made m = made_rest(60);
	struct run r = begin(&m, 60, 4);

	CHECK_EQ(r.wrong, 0);
	m.bpm = 12000;
	go(&m, 20, 255);
	r = go(&m, 20, 5);
	CHECK_EQ(r.wrong, 0);
	CHECK_EQ(r.sure, 20);
}

/* ---------------------------------------------------------------- what is left of before */

/* Begun anew, the same seconds give the same answers, whatever was there before */
static void test_begin(void)
{
	static struct pulse_rate first[40];

	for (unsigned round = 0; round < 4; round++) {
		struct made m = made_rest(93);
		struct pulse_second s;

		pulse_begin();
		for (unsigned i = 0; i < 40; i++) {
			struct pulse_rate r;

			made_second(&m, &s);
			r = feed(&s);
			if (round == 0)
				first[i] = r;
			CHECK_EQ(r.bpm, first[i].bpm);
			CHECK_EQ(r.confidence, first[i].confidence);
			CHECK_EQ(r.moving, first[i].moving);
		}
		/* Nothing is known in the first seconds, whatever was known before */
		CHECK_EQ(first[0].confidence, 0);
		/* Another arm each time: a fast heart, a walk, no light */
		m = made_rest(160);
		if (round == 1) {
			m.steps = 12000;
			m.shake = 2000;
			m.stepping = 900;
		} else if (round == 2) {
			m.missing = UINT32_MAX;
		}
		go(&m, 30, 255);
	}
}

/* Whatever comes in, what comes out is within its limits, and nothing breaks */
static void test_anything(void)
{
	struct made m = made_rest(60);
	struct pulse_second s;

	pulse_begin();
	for (unsigned i = 0; i < 1500; i++) {
		unsigned kind = made_random(&m, 6);

		for (unsigned n = 0; n < PULSE_HZ; n++) {
			uint32_t any = made_random(&m, 65536);

			s.light[n] = (uint16_t)(kind == 0 ? any :
						kind == 1 ? any % 2 * 65534 :
						kind == 2 ? 0 :
						kind == 3 ? 65534 - any % 3 :
						kind == 4 ? any % 2 * PULSE_MISSING :
							    20000 + any % 50);
		}
		kind = made_random(&m, 4);
		for (unsigned n = 0; n < PULSE_MOTION_HZ; n++) {
			int32_t any = (int32_t)made_random(&m, 65536) - 32768;

			s.motion[n].x = (int16_t)(kind == 0 ? any : kind == 1 ? -32768 : 0);
			s.motion[n].y = (int16_t)(kind == 0 ? any * 7 :
						  kind == 1 ? 32767 :
							      any % 9);
			s.motion[n].z = (int16_t)(kind == 0 ? any * 3 :
						  kind == 1 ? (any % 2 != 0 ? 32767 : -32768) :
							      1000);
		}
		feed(&s);
		if (made_random(&m, 50) == 0)
			pulse_begin();
	}
}

/*
 * The same numbers on the host and on the watch's processor. Whoever changes what the module does
 * puts in what the host says, after judge.py has said that it is better, and QEMU must agree.
 */
#define ANSWERS 0x2fbec34bU

static void test_same(void)
{
	struct made m = made_rest(66);
	struct pulse_second s;
	uint32_t sum = 2166136261U;

	pulse_begin();
	for (unsigned i = 0; i < 600; i++) {
		struct pulse_rate r;

		if (i % 20 == 0) {
			m.faster = (int)made_random(&m, 200) - 100 + (7500 - m.bpm) / 100;
			m.steps = made_random(&m, 3) == 0 ? 9000 + (int)made_random(&m, 8000) : 0;
			m.shake = m.steps != 0 ? 600 : 0;
			m.stepping = m.steps != 0 ? (int)made_random(&m, 500) : 0;
			m.waving = made_random(&m, 4) == 0 ? 500 : 0;
			m.waved = m.waving / 3;
			m.noise = 2 + (int)made_random(&m, 40);
			m.light = 2000 + (int)made_random(&m, 50000);
			m.missing = made_random(&m, 8) == 0 ? UINT32_MAX : 1U << 6 | 1U << 18;
		}
		made_second(&m, &s);
		r = feed(&s);
		sum = (sum ^ r.bpm) * 16777619U;
		sum = (sum ^ r.confidence) * 16777619U;
		sum = (sum ^ r.moving) * 16777619U;
	}
	if (sum != ANSWERS)
		printf("  the answers are 0x%08xU now\n", (unsigned)sum);
	CHECK_EQ(sum, ANSWERS);
}

void test_pulse(void)
{
	static const struct {
		const char *name;
		void (*test)(void);
	} all[] = {
		{ "rest", test_rest },
		{ "slow", test_slow },
		{ "limits", test_limits },
		{ "harmonics", test_harmonics },
		{ "breathing", test_breathing },
		{ "ramps", test_ramps },
		{ "uneven", test_uneven },
		{ "confidence", test_confidence },
		{ "steps alone", test_steps_alone },
		{ "walk", test_walk },
		{ "hidden", test_hidden },
		{ "through the steps", test_through_the_steps },
		{ "bursts", test_bursts },
		{ "moving", test_moving },
		{ "missing", test_missing },
		{ "none", test_none },
		{ "lamp", test_lamp },
		{ "loose", test_loose },
		{ "faint", test_faint },
		{ "now and then", test_now_and_then },
		{ "soon", test_soon },
		{ "drifting", test_drifting },
		{ "now", test_now },
		{ "no pulse", test_no_pulse },
		{ "gone", test_gone },
		{ "another", test_another },
		{ "begin", test_begin },
		{ "anything", test_anything },
		{ "same", test_same },
	};

	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		int before = test_failures;

		all[i].test();
		printf("%s: %d failure(s)\n", all[i].name, test_failures - before);
	}
}
