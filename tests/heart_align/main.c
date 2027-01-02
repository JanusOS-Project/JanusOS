// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The movement of a second of light (services/health/align.c), from batches as the collector gives
 * them (services/health/zephyr/motion.c): of any length, late, from an accelerometer whose clock
 * is fast or slow, with gaps and new beginnings. The same program runs on QEMU and, built by
 * tools/webota/test/pulse-align.test.mjs, on this machine.
 *
 * Each sample says which one it is, so that what comes out tells when it was taken.
 */
#include "../common/check.h"

#include "health/align.h"

#include <stdlib.h>

int test_failures;

#define N PULSE_MOTION_HZ

static struct align a;
static struct motion_sample out[N];

/* As good as any, and the same each time */
static uint32_t s_random;

static uint32_t some(uint32_t below)
{
	s_random = s_random * 1103515245U + 12345U;
	return (s_random >> 8) % below;
}

static struct motion_sample numbered(uint32_t n)
{
	return (struct motion_sample){ .x = (int16_t)(n & 0x7fff),
				       .y = (int16_t)(n >> 15),
				       .z = -7 };
}

static uint32_t number(const struct motion_sample *s)
{
	return (uint32_t)s->y << 15 | (uint16_t)s->x;
}

/* An accelerometer, its FIFO and the collector's stamps */
struct source {
	/* When sample 0 was taken, and the us between two, by the uptime */
	uint32_t begin;
	uint32_t period_us;
	uint32_t taken;
	uint32_t next;
	bool stream;
};

static uint32_t taken_at(const struct source *s, uint32_t n)
{
	return s->begin + (uint32_t)((uint64_t)n * s->period_us / 1000);
}

/* The FIFO has as many as it tells of, and is read so many ms later. Returns when that was */
static uint32_t collect(struct source *s, unsigned tells, unsigned late)
{
	struct motion_sample batch[32];
	uint32_t now = taken_at(s, s->taken + tells - 1) + late;
	unsigned count = 0;
	uint32_t first;

	while (count < 32 && (int32_t)(now - taken_at(s, s->taken)) >= 0)
		batch[count++] = numbered(s->taken++);
	/* As zephyr/motion.c does it */
	first = now - (count - 1) * MOTION_SAMPLE_MS;
	if (s->stream && (uint32_t)(first - s->next + MOTION_SAMPLE_MS / 2) <= MOTION_SAMPLE_MS)
		first = s->next;
	s->next = first + count * MOTION_SAMPLE_MS;
	s->stream = true;
	align_motion(&a, batch, count, first);
	return now;
}

/*
 * So many seconds, the light's from uptime at on, an accelerometer that is off by so many permille,
 * and batches of so many samples, or any number up to that, read up to late ms late
 */
static void stream(uint32_t at, int permille, unsigned tells, bool any, unsigned late,
		   unsigned seconds)
{
	struct source s = { .begin = at - 100 - some(20),
			    .period_us = MOTION_SAMPLE_MS * (1000 + permille) };
	uint32_t now = at, before = 0;
	unsigned twice = 0, skipped = 0, want;
	int worst = 0;

	align_begin(&a);
	for (unsigned n = 0; n < seconds; n++, at += 1000) {
		while (align_waits(&a, at, (int32_t)(now - at - 1000) > 0 ? now - at - 1000 : 0))
			now = collect(&s, any ? 1 + some(tells) : tells, some(late + 1));
		/* Of a long batch the stamps run away by themselves, as they are 20 ms apart */
		CHECK(align_second(&a, at, out) <= (tells > 10 ? 1 : 0));
		for (unsigned i = 0; i < N; i++) {
			uint32_t is = number(&out[i]);
			int off = (int)(taken_at(&s, is) - (at + i * MOTION_SAMPLE_MS));

			CHECK_EQ(out[i].z, -7);
			if (n != 0 || i != 0) {
				CHECK(is - before <= (late == 0 && tells <= 10 ? 2 : 3));
				twice += is == before;
				skipped += is == before + 2;
			}
			before = is;
			worst = abs(off) > worst ? abs(off) : worst;
		}
	}
	/* Half a sample by the choice, as much by the collector's stamps, what it was late, and
	 * what a batch runs away by. And two that the roundings are off by */
	if (worst > (int)(MOTION_SAMPLE_MS + late + 2 +
			  tells * MOTION_SAMPLE_MS * (unsigned)abs(permille) / 1000)) {
		printf("%d permille, batches of %u, %u ms late: %d ms off\n", permille, tells, late,
		       worst);
		CHECK(false);
	}
	/* And no more of them than the two clocks differ by */
	want = seconds * N * (unsigned)abs(permille) / 1000;
	if (late == 0) {
		CHECK((permille > 0 ? twice : skipped) <= want + 2);
		CHECK((permille > 0 ? twice : skipped) + 2 >= want);
		CHECK((permille > 0 ? skipped : twice) <= 2);
	}
}

static void test_streams(void)
{
	static const int clocks[] = { 0, 1, -1, 5, -5, 20, -20 };
	static const unsigned batches[] = { 1, 3, 4, 10, 25, 32 };

	for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		for (unsigned k = 0; k < sizeof(batches) / sizeof(batches[0]); k++) {
			for (unsigned late = 0; late < MOTION_SAMPLE_MS; late += 3) {
				uint32_t at = 1000 + some(1000);

				stream(at, clocks[i], batches[k], false, late, 60);
				stream(at, clocks[i], batches[k], true, late, 60);
			}
			/* The uptime goes round in the middle of it */
			stream(0U - 30000U, clocks[i], batches[k], false, 0, 60);
		}
	}
}

static void give(uint32_t first_number, unsigned count, uint32_t first)
{
	struct motion_sample batch[32];

	for (unsigned i = 0; i < count; i++)
		batch[i] = numbered(first_number + i);
	align_motion(&a, batch, count, first);
}

/* Exactly what was put in, where the two fit: what a replay has to give */
static void test_exact(void)
{
	static const unsigned lengths[] = { 1, 2, 3, 4, 7, 10, 16, 25, 32 };

	for (unsigned k = 0; k < sizeof(lengths) / sizeof(lengths[0]); k++) {
		unsigned given = 0;

		align_begin(&a);
		for (unsigned n = 0; n < 10; n++) {
			uint32_t at = 5000 + n * 1000;

			while (align_waits(&a, at, 0)) {
				give(given, lengths[k], 5000 + given * MOTION_SAMPLE_MS);
				given += lengths[k];
			}
			CHECK_EQ(align_second(&a, at, out), 0);
			for (unsigned i = 0; i < N; i++)
				CHECK_EQ(number(&out[i]), n * N + i);
		}
	}
}

/* An arm that is still: the collector waits for a movement, and tells nothing until then */
static void test_gaps(void)
{
	align_begin(&a);
	/* Up to 1000 + 29 * 20 = 1580, and from 1900 on */
	give(0, 30, 1000);
	CHECK(align_waits(&a, 1000, 0));
	give(100, 32, 1900);
	CHECK(!align_waits(&a, 1000, 0));
	/* 1620 to 1860: the ones beside them are near enough to a sample */
	CHECK_EQ(align_second(&a, 1000, out), 13);
	for (unsigned i = 0; i < N; i++)
		CHECK_EQ(number(&out[i]), i < 30 ? i : i < 44 ? 29 : i == 44 ? 100 : 55 + i);
	/* Nothing more: it waits for that as long as it may, once */
	CHECK(align_waits(&a, 2000, 0));
	CHECK(align_waits(&a, 2000, ALIGN_WAIT_MS - 1));
	CHECK(!align_waits(&a, 2000, ALIGN_WAIT_MS));
	CHECK_EQ(align_second(&a, 2000, out), 22);
	CHECK_EQ(number(&out[N - 1]), 131);
	CHECK(align_waits(&a, 3000, 0));
	CHECK_EQ(align_second(&a, 3000, out), N);
	CHECK_EQ(number(&out[0]), 131);
	CHECK(!align_waits(&a, 4000, 0));
	CHECK_EQ(align_second(&a, 4000, out), N);
	CHECK_EQ(number(&out[N - 1]), 131);
	/* It moves again */
	give(200, 5, 5800);
	CHECK(align_waits(&a, 5000, 0));
	give(205, 15, 5900);
	CHECK(!align_waits(&a, 5000, 0));
	CHECK_EQ(align_second(&a, 5000, out), 39);
	CHECK_EQ(number(&out[38]), 131);
	CHECK_EQ(number(&out[39]), 200);
	CHECK_EQ(number(&out[N - 1]), 209);
	/* A gap longer than what is kept */
	give(300, 32, 1000000);
	CHECK(!align_waits(&a, 6000, 0));
	(void)align_second(&a, 6000, out);
	CHECK_EQ(number(&out[N - 1]), 219);
	CHECK_EQ(align_second(&a, 1000000, out), 17);
	CHECK_EQ(number(&out[0]), 300);
}

/* None at all, as on a watch without one; and one that comes after the light began */
static void test_none(void)
{
	align_begin(&a);
	CHECK(align_waits(&a, 1000, 0));
	CHECK(!align_waits(&a, 1000, ALIGN_WAIT_MS));
	CHECK_EQ(align_second(&a, 1000, out), N);
	for (unsigned i = 0; i < N; i++)
		CHECK(out[i].x == 0 && out[i].y == 0 && out[i].z == 0);
	for (unsigned n = 2; n < 20; n++) {
		CHECK(!align_waits(&a, n * 1000, 0));
		CHECK_EQ(align_second(&a, n * 1000, out), N);
	}
	/* Before the first one the arm was where that one has it */
	align_begin(&a);
	give(50, 30, 1500);
	CHECK(!align_waits(&a, 1000, 0));
	CHECK_EQ(align_second(&a, 1000, out), 24);
	CHECK_EQ(number(&out[0]), 50);
	CHECK_EQ(number(&out[24]), 50);
	CHECK_EQ(number(&out[N - 1]), 74);
	/* And what was there before the light began is nobody's */
	align_begin(&a);
	CHECK_EQ(align_second(&a, 1000, out), N);
	CHECK_EQ(out[0].z, 0);
}

/* Started anew after lost samples: its stamps are others, and may go back */
static void test_restart(void)
{
	align_begin(&a);
	give(0, 20, 1000);
	/* This batch was read 160 ms late, and the one after it was not */
	give(20, 10, 1560);
	give(30, 32, 1600);
	CHECK(!align_waits(&a, 1000, 0));
	CHECK_EQ(align_second(&a, 1000, out), 6);
	for (unsigned i = 1; i < N; i++)
		CHECK(number(&out[i]) >= number(&out[i - 1]));
	CHECK_EQ(number(&out[28]), 20);
	CHECK_EQ(number(&out[30]), 30);
	CHECK_EQ(number(&out[N - 1]), 49);
}

int main(void)
{
	test_exact();
	test_streams();
	test_gaps();
	test_none();
	test_restart();
	printf("%d failure(s)\n", test_failures);
	exit(test_failures ? 1 : 0);
}
