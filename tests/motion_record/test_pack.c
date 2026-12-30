// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The packing (trace/record.c): whatever samples and marks go in come out again, from each page by
 * itself, and what does not fit is counted.
 */
#include "decode.h"
#include "harness.h"

#include <zephyr/sys/util.h>

#include <string.h>

#define SAMPLES 4000

struct expected {
	uint32_t ms;
	int16_t mg[3];
	uint8_t join;
};

static struct expected s_told[SAMPLES];
static unsigned s_count, s_read, s_wrong;
static uint32_t s_random;
static unsigned s_ready;

static uint32_t random_bits(void)
{
	s_random = s_random * 1664525U + 1013904223U;
	return s_random >> 8;
}

static void on_ready(void)
{
	s_ready++;
}

static void read_sample(uint32_t ms, const int16_t *mg, enum record_join join)
{
	const struct expected *e = &s_told[s_read];

	if (s_read >= s_count || e->ms != ms || memcmp(e->mg, mg, sizeof(e->mg)) ||
	    /* A block or a page may begin anywhere */
	    (join != e->join && !(e->join == RECORD_NEXT && join == RECORD_AGAIN)))
		s_wrong++;
	s_read++;
}

static uint32_t s_marks, s_mark_sum;

static void read_mark(enum record_mark mark, uint32_t ms, const uint8_t *data, size_t size)
{
	s_marks++;
	s_mark_sum += mark + ms;
	for (size_t i = 0; i < size; i++)
		s_mark_sum += data[i];
}

static const struct decoder s_decoder = { .sample = read_sample, .mark = read_mark };

/* Read every page there is, as the storing side does: how many */
static unsigned drain(void)
{
	struct record_page *page;
	unsigned pages = 0;

	while ((page = record_oldest(true)) != NULL) {
		if (page->magic != RECORD_MAGIC || !page_read(page, &s_decoder))
			s_wrong++;
		record_stored();
		pages++;
	}
	return pages;
}

/* Samples of a kind, in batches of any length, with boundaries and corrected times among them */
static void round_trip(const char *name, void (*make)(unsigned i, int16_t *mg))
{
	static int16_t batch[32][3];
	uint32_t ms = 0xffffff00; /* over the wrap of the uptime too */
	unsigned pages = 0;

	s_count = s_read = s_wrong = 0;
	record_begin(false, on_ready);
	while (s_count < SAMPLES) {
		unsigned n = MIN(1 + random_bits() % 32, SAMPLES - s_count);
		enum record_join join = RECORD_NEXT;

		if (!s_count || random_bits() % 40 == 0) {
			join = s_count && random_bits() % 2 ? RECORD_RESUME : RECORD_RESET;
			ms += random_bits() % 100000;
		} else if (random_bits() % 40 == 0) {
			ms += 11;
		}
		for (unsigned i = 0; i < n; i++) {
			struct expected *e = &s_told[s_count + i];

			make(s_count + i, batch[i]);
			memcpy(e->mg, batch[i], sizeof(e->mg));
			e->ms = ms + i * 20;
			e->join = i ? RECORD_NEXT : join;
		}
		s_count += n;
		record_motion(batch[0], n, ms, join);
		ms += n * 20;
		pages += drain();
	}
	record_end();
	pages += drain();
	CHECK_EQ(s_wrong, 0);
	CHECK_EQ(s_read, SAMPLES);
	printf("%s: %u samples in %u pages, %u bytes in 100 samples\n", name, s_count, pages,
	       pages * RECORD_PAGE * 100 / s_count);
}

static void make_still(unsigned i, int16_t *mg)
{
	ARG_UNUSED(i);
	mg[0] = 12;
	mg[1] = -7;
	mg[2] = 1003;
}

static void make_noise(unsigned i, int16_t *mg)
{
	make_still(i, mg);
	for (unsigned axis = 0; axis < 3; axis++)
		mg[axis] += (int16_t)(random_bits() % 9) - 4;
}

static void make_ends(unsigned i, int16_t *mg)
{
	mg[0] = i % 2 ? INT16_MAX : INT16_MIN;
	mg[1] = i % 2 ? INT16_MIN : INT16_MAX;
	mg[2] = i % 3 ? INT16_MIN : 0;
}

static void make_any(unsigned i, int16_t *mg)
{
	ARG_UNUSED(i);
	for (unsigned axis = 0; axis < 3; axis++)
		mg[axis] = (int16_t)random_bits();
}

static void make_steps(unsigned i, int16_t *mg)
{
	/* A long time still, then one large difference, on one axis at a time */
	make_still(i, mg);
	mg[i / 100 % 3] = i % 100 == 50 ? -32768 : 32767;
}

static void test_full(void)
{
	static const int16_t mg[3] = { 1, 2, 3 };
	struct record_counts c;
	uint32_t ms = 1000;

	/* Without anybody who stores: the oldest stay, and what comes then is counted */
	record_begin(false, on_ready);
	do {
		record_mark(RECORD_KEY, ms++, "ab", 2);
		record_counts(&c);
	} while (!c.lost && ms < 1000000);
	CHECK_EQ(c.first, 0);
	CHECK_EQ(c.end, CONFIG_JANUS_RECORD_PAGES);
	CHECK_EQ(c.lost, 1);
	CHECK_EQ(ms, 1001 + CONFIG_JANUS_RECORD_PAGES * (sizeof(s_page.body) / 8));
	for (unsigned i = 0; i < 40; i++)
		record_motion(mg, 1, ms + i * 20, RECORD_NEXT);
	record_counts(&c);
	CHECK_EQ(c.lost, 2);
	/* With room again it goes on, and the page says what is missing */
	CHECK(record_oldest(false) != NULL);
	record_stored();
	record_motion(mg, 1, ms + 40 * 20, RECORD_NEXT);
	record_end();
	record_counts(&c);
	CHECK_EQ(c.lost, 2);
	CHECK_EQ(c.end, CONFIG_JANUS_RECORD_PAGES + 1);
	CHECK(record_copy(c.end - 1, &s_page));
	CHECK_EQ(s_page.lost, 2);
	CHECK(!record_copy(0, &s_page) && !record_copy(c.end, &s_page));
	/* Of a page's own, though it goes on from samples that are lost */
	CHECK_EQ(s_page.body[0] >> 5, 4 + RECORD_AGAIN);
	while (record_oldest(false))
		record_stored();

	/* As a ring the newest stay */
	record_begin(true, on_ready);
	for (ms = 0; ms < 2 * CONFIG_JANUS_RECORD_PAGES * (sizeof(s_page.body) / 8); ms++)
		record_mark(RECORD_KEY, ms, "ab", 2);
	record_end();
	record_counts(&c);
	CHECK_EQ(c.lost, 0);
	CHECK_EQ(c.end - c.first, CONFIG_JANUS_RECORD_PAGES);
	CHECK_EQ(c.end, 2 * CONFIG_JANUS_RECORD_PAGES);
	CHECK(record_oldest(true) == NULL);
	CHECK(record_copy(c.end - 1, &s_page));
	s_marks = s_wrong = 0;
	CHECK(page_read(&s_page, &s_decoder));
	CHECK_EQ(s_marks, sizeof(s_page.body) / 8);
}

static void test_marks(void)
{
	static const uint8_t most[RECORD_MARK_MAX + 1] = { 1 };
	struct record_counts c;

	/* Off, nothing is kept */
	record_begin(false, NULL);
	record_end();
	record_touch(1, 1, true);
	record_touch(1, 1, false);
	record_panel(true);
	record_motion((const int16_t[]){ 0, 0, 0 }, 1, 0, RECORD_RESET);
	record_flush();
	record_counts(&c);
	CHECK_EQ(c.end, 0);

	s_marks = s_mark_sum = s_wrong = 0;
	record_begin(false, on_ready);
	record_mark(RECORD_START, 100, most, RECORD_MARK_MAX);
	record_mark(RECORD_START, 100, most, sizeof(most)); /* too long */
	record_mark(RECORD_STOP, 200, NULL, 0);
	record_crown(0, 0); /* nothing */
	record_end();
	CHECK_EQ(drain(), 1);
	CHECK_EQ(s_marks, 2);
	CHECK_EQ(s_mark_sum, RECORD_START + 100 + 1 + RECORD_STOP + 200);
	CHECK_EQ(s_wrong, 0);

	/* The finger: each change once, and full pages wait until it leaves, or half are full */
	record_begin(false, on_ready);
	s_marks = s_ready = 0;
	record_touch(5, 6, true);
	record_touch(5, 6, true);
	record_touch(6, 6, true);
	for (unsigned i = 0; i < sizeof(s_page.body) / 8; i++)
		record_mark(RECORD_KEY, i, "ab", 2);
	record_counts(&c);
	CHECK_EQ(c.end, 1);
	CHECK_EQ(s_ready, 0);
	CHECK(record_oldest(false) == NULL);
	record_touch(6, 6, false);
	CHECK_EQ(s_ready, 1);
	CHECK(record_oldest(false) != NULL);
	record_touch(6, 6, true);
	while (c.end < CONFIG_JANUS_RECORD_PAGES / 2) {
		record_mark(RECORD_KEY, 1, "ab", 2);
		record_counts(&c);
	}
	CHECK_EQ(s_ready, 2);
	CHECK(record_oldest(false) != NULL);
	record_touch(7, 7, false);
	record_end();
	s_marks = 0;
	drain();
	CHECK_EQ(s_wrong, 0);
}

void test_pack(void)
{
	run("full", test_full);
	run("marks", test_marks);
	round_trip("still", make_still);
	round_trip("noise", make_noise);
	round_trip("ends", make_ends);
	round_trip("any", make_any);
	round_trip("steps", make_steps);
}
