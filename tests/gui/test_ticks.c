// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the pulses felt as something passes its marks (gui/ticks.h), asked of the haptics
 * service, whose place a spy has (test_crown.c).
 */
#include "harness.h"
#include "gui/gui.h"
#include "gui/ticks.h"

/* The pulses a motion of so many marks asks for, one mark each every ms: how many, and the least
 * and the most time between two of them */
struct felt {
	unsigned count;
	uint32_t least, most;
};

static struct felt passed(int marks, uint32_t every, uint32_t frame)
{
	struct gui_ticks t = { 0 };
	struct felt f = { .least = UINT32_MAX };
	uint32_t last = 0, from = osal_time_ms();
	int way = marks > 0 ? 1 : -1;

	gui_ticks_start(&t, 0);
	for (uint32_t at = 0; at < every * (uint32_t)(marks * way) + frame; at += frame) {
		uint32_t was = t.pulsed;
		bool felt = t.felt;

		gui_ticks_pass(&t, way * (int32_t)(at / every), from + at);
		if (t.felt && (!felt || t.pulsed != was)) {
			if (f.count++) {
				f.least = LV_MIN(f.least, from + at - last);
				f.most = LV_MAX(f.most, from + at - last);
			}
			last = from + at;
		}
	}
	dc_exec_run(gui_dc_exec());
	return f;
}

void test_ticks(void)
{
	struct gui_ticks t = { 0 };
	struct felt f;

	for (int way = -1; way <= 1; way += 2) {
		/* Slow enough for the motor each is felt, as many as there are */
		f = passed(way * 10, 200, 17);
		CHECK_EQ(f.count, 10);
		f = passed(way * 10, 100, 17);
		CHECK_EQ(f.count, 10);
		/* Faster, every second or third, as evenly as the frames are */
		f = passed(way * 40, 40, 17);
		CHECK(f.count >= 18 && f.count <= 21);
		CHECK(f.least >= CONFIG_JANUS_GUI_TICK_GAP_MS && f.most <= 40 * 3 + 17);
		f = passed(way * 60, 25, 17);
		CHECK(f.count >= 17 && f.count <= 21);
		CHECK(f.least >= CONFIG_JANUS_GUI_TICK_GAP_MS && f.most <= 25 * 4 + 2 * 17);
		/* Several in a frame are one */
		f = passed(way * 200, 5, 17);
		CHECK(f.count >= 8 && f.count <= 16);
		CHECK(f.least >= CONFIG_JANUS_GUI_TICK_GAP_MS);
	}
	/* Where it is put says nothing, and an end is felt once until it moves again */
	gui_ticks_start(&t, 7);
	gui_ticks_pass(&t, 7, 1000);
	CHECK(!t.felt);
	gui_ticks_end(&t, 1, 1000);
	CHECK(t.felt);
	CHECK_EQ(t.pulsed, 1000);
	gui_ticks_end(&t, 1, 1200);
	CHECK_EQ(t.pulsed, 1000);
	gui_ticks_pass(&t, 6, 1400);
	CHECK_EQ(t.pulsed, 1400);
	gui_ticks_end(&t, 1, 1600);
	CHECK_EQ(t.pulsed, 1600);
	gui_ticks_end(&t, -1, 1800);
	CHECK_EQ(t.pulsed, 1800);
	dc_exec_run(gui_dc_exec());
}
