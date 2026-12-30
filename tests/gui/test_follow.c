// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: a position that follows the crown (gui/follow.h), under a crown whose four contacts
 * come 8 ms apart at each detent, looked at once a scan of the panel.
 */
#include "harness.h"
#include "gui/follow.h"

#include <stdlib.h>

#define SCAN_MS	   17
#define CONTACT_MS 8

static const struct gui_follow_pace s_pace = { .share = 250, .least = 240, .most = 780 };

/* What the scans of a turn showed, from its third detent to its last: how far the position moved
 * from one to the next, and how far it was behind the crown at most */
struct seen {
	int least, most, sum, scans, behind;
	/* From the last contact until it has arrived, in ms */
	int arrives;
	bool back, past;
};

static struct seen turned(int detents, unsigned every, int way)
{
	struct gui_follow f;
	struct seen s = { .least = INT32_MAX };
	uint32_t end = (uint32_t)(detents - 1) * every + 3 * CONTACT_MS;
	int crown = 0, was = 0;

	gui_follow_set(&f, 0);
	for (uint32_t t = 0; t < end + 2000; t++) {
		int pos;

		for (int d = 0; d < detents; d++) {
			uint32_t at = t - (uint32_t)d * every;

			if (t >= (uint32_t)d * every && at < 4 * CONTACT_MS && !(at % CONTACT_MS)) {
				crown += way * GUI_FOLLOW_ONE;
				gui_follow_turn(&f, crown, way, t);
			}
		}
		if (t % SCAN_MS)
			continue;
		gui_follow_step(&f, &s_pace, t);
		pos = f.pos * way;
		s.back = s.back || pos < was;
		s.past = s.past || pos > crown * way;
		if (t > 2 * every && t <= (uint32_t)(detents - 1) * every) {
			s.least = LV_MIN(s.least, pos - was);
			s.most = LV_MAX(s.most, pos - was);
			s.sum += pos - was;
			s.scans++;
			s.behind = LV_MAX(s.behind, crown * way - pos);
		}
		was = pos;
		if (!f.running && t > end) {
			s.arrives = (int)(t - end);
			break;
		}
	}
	CHECK_EQ(f.pos, way * detents * 4 * GUI_FOLLOW_ONE);
	CHECK_EQ(f.speed, 0);
	return s;
}

/* However slow the turn, the picture never rests between two detents, nor falls far behind */
static void even(void)
{
	static const unsigned every[] = { 400, 250, 150, 80, 40 };

	for (unsigned i = 0; i < sizeof(every) / sizeof(every[0]); i++) {
		for (int way = -1; way <= 1; way += 2) {
			struct seen s = turned(12, every[i], way);
			int mean = s.sum / LV_MAX(s.scans, 1);

			CHECK(!s.back);
			CHECK(!s.past);
			CHECK(s.least * 100 >= mean * 35);
			CHECK(s.most * 100 <= mean * 175);
			CHECK(s.behind <= 3 * 4 * GUI_FOLLOW_ONE);
			CHECK(s.arrives > 0 && s.arrives <= 700);
		}
	}
}

/* Turned round it slows down and comes back, with no jump of its position or speed */
static void reversed(void)
{
	struct gui_follow f;
	int speed = 0;

	gui_follow_set(&f, 100 * GUI_FOLLOW_ONE);
	for (uint32_t t = 1000; t < 2000; t += 4) {
		int before = f.pos;

		if (t == 1000)
			gui_follow_turn(&f, 120 * GUI_FOLLOW_ONE, 4, t);
		if (t == 1060)
			gui_follow_turn(&f, 95 * GUI_FOLLOW_ONE, -4, t);
		gui_follow_step(&f, &s_pace, t);
		CHECK(abs(f.pos - before) <= 2 * GUI_FOLLOW_ONE);
		CHECK(abs(f.speed - speed) <= 65536 / 8);
		speed = f.speed;
	}
	CHECK_EQ(f.pos, 95 * GUI_FOLLOW_ONE);
	CHECK(!f.running);
}

/* Late steps, a wrap of the clock and a long gap end where the others do */
static void clocks(void)
{
	struct gui_follow a, b, c;
	uint32_t t0 = UINT32_MAX - 100;

	gui_follow_set(&a, 0);
	gui_follow_turn(&a, 40 * GUI_FOLLOW_ONE, 4, t0);
	b = c = a;
	for (uint32_t t = 0; t <= 240; t += 4)
		gui_follow_step(&a, &s_pace, t0 + t);
	for (uint32_t t = 0; t <= 240; t += 60)
		gui_follow_step(&b, &s_pace, t0 + t);
	CHECK_EQ(a.pos, b.pos);
	CHECK_EQ(a.speed, b.speed);
	CHECK(a.running);
	CHECK(!gui_follow_step(&c, &s_pace, t0 + 600));
	CHECK_EQ(c.pos, 40 * GUI_FOLLOW_ONE);
	/* At rest a step changes nothing */
	CHECK(!gui_follow_step(&c, &s_pace, t0 + 900));
	CHECK_EQ(c.pos, 40 * GUI_FOLLOW_ONE);
}

/* Without a turn it goes at the pace of a turn's end, and ahead of itself it is never past the
 * place it goes to */
static void aimed(void)
{
	struct gui_follow f;
	uint32_t t;

	gui_follow_set(&f, 0);
	CHECK_EQ(gui_follow_ahead(&f, 50), 0);
	gui_follow_aim(&f, -64 * GUI_FOLLOW_ONE, 0);
	for (t = 0; f.running && t < 1000; t += 4) {
		gui_follow_step(&f, &s_pace, t);
		CHECK(gui_follow_ahead(&f, 20) <= f.pos);
		CHECK(gui_follow_ahead(&f, 400) >= f.target);
	}
	CHECK_EQ(f.pos, -64 * GUI_FOLLOW_ONE);
	CHECK(t >= s_pace.least && t <= 2U * s_pace.least);
}

/* A turn goes on until its next detent is a quarter overdue, by the pace it has */
static void turning(void)
{
	static const unsigned every[] = { 60, 150, 400, 900 };
	struct gui_follow f;

	gui_follow_set(&f, 0);
	CHECK(!gui_follow_turning(&f, 0));
	CHECK(!gui_follow_turning(&f, 1000));
	for (unsigned i = 0; i < sizeof(every) / sizeof(every[0]); i++) {
		uint32_t t = UINT32_MAX - 1000, last = 0, over;

		gui_follow_set(&f, 0);
		for (int d = 0; d < 12; d++, t += every[i]) {
			for (int c = 0; c < 4; c++) {
				last = t + (uint32_t)(c * CONTACT_MS);
				gui_follow_turn(&f, (d * 4 + c + 1) * GUI_FOLLOW_ONE, 1, last);
			}
			CHECK(gui_follow_turning(&f, last));
			CHECK(gui_follow_turning(&f, last + 30));
		}
		for (over = 0; over < 2000 && gui_follow_turning(&f, last + over); over++)
			;
		/* A turn slower than the slowest is one of single detents, each a quick one */
		if (every[i] <= 400)
			CHECK(over * 100 >= every[i] * 115 && over * 100 <= every[i] * 135);
		CHECK(over <= GUI_FOLLOW_OVER_MS + 1);
		/* Whether it has arrived is another matter; and aimed somewhere it is no turn */
		gui_follow_turn(&f, 100 * GUI_FOLLOW_ONE, 1, last + 3000);
		CHECK(gui_follow_turning(&f, last + 3001));
		gui_follow_aim(&f, 0, last + 3002);
		CHECK(f.running);
		CHECK(!gui_follow_turning(&f, last + 3002));
	}
}

void test_follow(void)
{
	even();
	reversed();
	clocks();
	aimed();
	turning();
}
