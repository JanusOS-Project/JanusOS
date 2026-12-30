// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the trace recorder, on a clock the test turns itself. A span over the wrap of the
 * clock, the age of an input until its frame, totals beyond the ring's length, the gaps between
 * frames, the time to the motion an input asks for, the pace, the report and a reset.
 */

#include "harness.h"
#include "trace/ui.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

#ifdef CONFIG_JANUS_GUI_PROFILE
static uint32_t tick;

static uint32_t clock_ticks(void)
{
	return tick;
}

static uint32_t half(uint32_t cycles)
{
	return cycles / 2;
}

/* What an input asked for is answered by the first whole frame of the next motion, once */
static void answers(void)
{
	struct ui_pace pace;

	ui_trace_reset();
	/* A motion nobody asked for */
	ui_trace_motion();
	ui_trace_presented(ui_trace_stamp(true));
	CHECK_EQ(ui_trace_total(UI_RESPONSE).count, 0);
	/* Lifted 3 ms ago, no motion yet: a frame in between is no answer */
	ui_trace_ask(3);
	ui_trace_presented(ui_trace_stamp(true));
	CHECK_EQ(ui_trace_total(UI_RESPONSE).count, 0);
	tick += 2 * 40000;
	ui_trace_motion();
	/* The part of a frame that does not complete it does not take the answer */
	CHECK(!ui_trace_stamp(false).answers);
	tick += 2 * 5000;
	ui_trace_presented(ui_trace_stamp(true));
	ui_trace_presented(ui_trace_stamp(true));
	CHECK_EQ(ui_trace_total(UI_RESPONSE).count, 1);
	CHECK_EQ(ui_trace_total(UI_RESPONSE).worst, 48000);
	/* A second input takes the place of the first */
	ui_trace_ask(0);
	tick += 2 * 500000;
	ui_trace_ask(0);
	tick += 2 * 20000;
	ui_trace_motion();
	ui_trace_presented(ui_trace_stamp(true));
	ui_trace_pace(&pace);
	CHECK_EQ(pace.answers, 2);
	CHECK_EQ(pace.answer_median, 20000);
	CHECK_EQ(pace.answer_longest, 48000);
	/* Two seconds later nothing answers it any more */
	ui_trace_ask(0);
	tick += 2 * 2000000;
	ui_trace_motion();
	ui_trace_presented(ui_trace_stamp(true));
	CHECK_EQ(ui_trace_total(UI_RESPONSE).count, 2);
}

/* 18 frames a scan apart, two that skipped one, and a pause */
static void pace(void)
{
	struct ui_pace p;

	ui_trace_reset();
	ui_trace_record(UI_TE, 17500, 1);
	ui_trace_record(UI_TE, 900000, 1);
	for (unsigned i = 0; i < 22; i++) {
		tick += 2 * (i == 7 || i == 9 ? 35000 : i == 15 ? 400000 : 17500);
		ui_trace_record(UI_PRESENT, 0, 1);
	}
	ui_trace_pace(&p);
	CHECK_EQ(p.scan, 17500);
	CHECK_EQ(p.gaps, 20);
	CHECK_EQ(p.skipped, 2);
	CHECK_EQ(p.median, 17500);
	CHECK_EQ(p.p95, 35000);
	CHECK_EQ(p.longest, 35000);
}

static void report(void)
{
	char out[512], small[48];
	uint32_t at;

	CHECK(ui_trace_report("perf", out, sizeof(out)) > 0);
	CHECK(strstr(out, "gaps=20 median_us=17500 ") != NULL);
	CHECK(strstr(out, "skipped=2 ") != NULL);
	CHECK(ui_trace_report("perf stages", out, sizeof(out)) > 0);
	CHECK(strstr(out, "\npresent,22,") != NULL);
	CHECK(strstr(out, "\nresolve,") == NULL);
	CHECK_EQ(ui_trace_report("perf stages", small, sizeof(small)), -ENOSPC);
	at = ui_trace_next();
	ui_trace_record(UI_RESOLVE, 77, 1);
	ui_trace_record(UI_RESOLVE, 78, 1);
	snprintf(out, sizeof(out), "perf samples %u", at);
	/* One line fits, and the next one is asked for by its number */
	CHECK(ui_trace_report(out, small, 40) > 0);
	CHECK(strstr(small, ",77,resolve,1\n") != NULL);
	CHECK(strstr(small, ",78,") == NULL);
	snprintf(out, sizeof(out), "perf samples %u", at + 1);
	CHECK(ui_trace_report(out, small, sizeof(small)) > 0);
	CHECK(strstr(small, ",78,resolve,1\n") != NULL);
	snprintf(out, sizeof(out), "perf samples %u", at + 2);
	CHECK_EQ(ui_trace_report(out, small, sizeof(small)), 0);
	snprintf(out, sizeof(out), "perf samples %u", at + 3);
	CHECK_EQ(ui_trace_report(out, small, sizeof(small)), -ERANGE);
	CHECK_EQ(ui_trace_report("perf samples ", out, sizeof(out)), -EINVAL);
	CHECK_EQ(ui_trace_report("perf samples 1x", out, sizeof(out)), -EINVAL);
	CHECK_EQ(ui_trace_report("performance", out, sizeof(out)), -EINVAL);
	CHECK_EQ(ui_trace_report("perf reset", out, sizeof(out)), 0);
	CHECK_EQ(ui_trace_total(UI_RESOLVE).count, 0);
	CHECK_EQ(ui_trace_report("perf samples 0", out, sizeof(out)), -ERANGE);
}

void test_trace(void)
{
	struct ui_sample sample;
	struct ui_input_stamp input;
	struct ui_total total;
	uint32_t start, first, age, gaps[3];

	ui_trace_init(clock_ticks, half);
	first = ui_trace_next();
	tick = UINT32_MAX - 9;
	start = ui_trace_begin();
	tick = 10;
	ui_trace_end(UI_LAYOUT, start, 1);
	CHECK(ui_trace_read(first, &sample));
	CHECK_EQ(sample.us, 10);
	CHECK_EQ(sample.stage, UI_LAYOUT);
	ui_trace_input(4);
	tick += 800;
	ui_trace_input(0);
	input = ui_trace_stamp(true);
	CHECK(ui_trace_consume(&age));
	CHECK_EQ(age, 4400);
	CHECK(!ui_trace_consume(&age));
	tick += 1000;
	ui_trace_presented(input);
	ui_trace_presented(ui_trace_stamp(true));
	CHECK_EQ(ui_trace_total(UI_INPUT_PRESENT).worst, 4900);
	CHECK_EQ(ui_trace_total(UI_INPUT_PRESENT).count, 1);
	for (uint32_t i = 0; i < 320; i++)
		ui_trace_record(UI_FLUSH, i, 1000);
	total = ui_trace_total(UI_FLUSH);
	CHECK_EQ(total.count, 320);
	CHECK_EQ(total.worst, 319);
	CHECK_EQ(total.us, 319 * 160);
	CHECK_EQ(total.value, 320000);
	CHECK(!ui_trace_read(first, &sample));
	CHECK(!ui_trace_read(ui_trace_next(), &sample));
	CHECK(ui_trace_read(ui_trace_next() - 1, &sample));
	CHECK_EQ(sample.us, 319);
	ui_trace_reset();
	CHECK(!ui_trace_read(ui_trace_next() - 1, &sample));
	CHECK_EQ(ui_trace_total(UI_FLUSH).count, 0);
	for (unsigned i = 0; i < 145; i++) {
		tick += 34;
		ui_trace_record(UI_TE_WAIT, 0, 1);
		tick += i % 2 ? 10 : 2;
		ui_trace_record(UI_PRESENT, 0, 1);
	}
	CHECK_EQ(ui_trace_scan_gaps(gaps, 3), 3);
	CHECK_EQ(gaps[2], 22);
	CHECK_EQ(ui_trace_present_gaps(gaps, 3), 3);
	CHECK_EQ(gaps[2], 18);
	ui_trace_reset();
	CHECK_EQ(ui_trace_scan_gaps(gaps, 3), 0);
	CHECK_EQ(ui_trace_present_gaps(gaps, 3), 0);
	answers();
	pace();
	report();
	ui_trace_init(NULL, NULL);
}
#endif
