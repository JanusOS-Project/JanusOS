// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: how a Picker's options move (loader/wheel.h), under a crown whose four contacts come
 * 8 ms apart at each detent, and under a finger. What is seen, what is selected and what is felt
 * have to be the same thing at the same time.
 */
#include "harness.h"

#include "gui/crown.h"
#include "gui/gui.h"
#include "loader/loader.h"
#include "loader/plan.h"
#include "loader/wheel.h"
#include "screen/pointer.h"

#include <stdlib.h>

#define PAGE	   "t_wheel"
#define CONTACT_MS 8
#define CHANGES	   64

static lv_obj_t *s_page, *s_minutes, *s_five;
static struct gui_pointer *s_pointer;
static lv_indev_t *s_indev;

/* What a motion showed: when each option came to the middle, the pulses asked for meanwhile, and
 * how many of its frames stood still between its second detent and its last */
static struct {
	uint32_t change[CHANGES], pulse[CHANGES];
	unsigned changes, pulses, still, frames;
	uint32_t from, to;
	int32_t option, y;
} s_seen;

static void look(lv_obj_t *picker, bool count)
{
	int32_t y = lv_obj_get_style_y(lv_obj_get_child(picker, 0), LV_PART_MAIN);
	int32_t option = (int32_t)lv_roller_get_selected(picker);

	if (option != s_seen.option && s_seen.changes < CHANGES)
		s_seen.change[s_seen.changes++] = osal_time_ms();
	if (count) {
		s_seen.frames++;
		s_seen.still += y == s_seen.y;
	}
	s_seen.option = option;
	s_seen.y = y;
}

static void start(lv_obj_t *picker)
{
	uint32_t drop[CHANGES];

	dc_exec_run(gui_dc_exec());
	(void)test_pulses(drop, NULL, CHANGES);
	memset(&s_seen, 0, sizeof(s_seen));
	look(picker, false);
	s_seen.changes = 0;
}

static void end(lv_obj_t *picker)
{
	for (unsigned t = 0; t < 3000 && wheel_moving(picker); t += 5) {
		osal_sleep_ms(5);
		gui_step();
		look(picker, false);
	}
	CHECK(!wheel_moving(picker));
	dc_exec_run(gui_dc_exec());
	s_seen.pulses = test_pulses(s_seen.pulse, NULL, CHANGES);
}

/* So many detents of the crown, one each every ms */
static void turn(lv_obj_t *picker, int detents, uint32_t every)
{
	int way = detents > 0 ? 1 : -1, left = detents * way * 4;
	uint32_t from = osal_time_ms(), last = 0;

	start(picker);
	for (int i = 0; left;) {
		uint32_t t = osal_time_ms() - from;
		int phases = 0, steps = 0;

		while (left && t >= (uint32_t)(i / 4) * every + (uint32_t)(i % 4) * CONTACT_MS) {
			phases += way;
			steps += i % 4 == 3 ? way : 0;
			i++;
			left--;
		}
		if (phases)
			CHECK(gui_crown_turn(s_page, steps, phases));
		gui_step();
		if (t - last >= 34) {
			look(picker, t > every && left > 4);
			last = t;
		} else {
			int32_t y = s_seen.y;

			look(picker, false);
			s_seen.y = y;
		}
		osal_sleep_ms(2);
	}
	end(picker);
}

static int32_t value(lv_obj_t *picker)
{
	int32_t v = -1;

	CHECK(plan_picker_value(picker, &v));
	return v;
}

/* Every pulse comes with an option, a motor's start before it is in the middle */
static void check_together(void)
{
	for (unsigned i = 0; i < s_seen.pulses; i++) {
		uint32_t nearest = UINT32_MAX;

		for (unsigned k = 0; k < s_seen.changes; k++)
			nearest = LV_MIN(nearest,
					 (uint32_t)abs((int)(s_seen.change[k] - s_seen.pulse[i])));
		CHECK(nearest <= CONFIG_JANUS_GUI_TICK_LEAD_MS + 20);
		if (i)
			CHECK(s_seen.pulse[i] - s_seen.pulse[i - 1] >=
			      CONFIG_JANUS_GUI_TICK_GAP_MS);
	}
}

static void check_crown(void)
{
	/* The first detent brings the next option at once, a second too many does no harm */
	static const int brings[] = { 0, 1, 1, 2, 3, 3, 4 };

	for (int detents = 1; detents <= 6; detents++) {
		for (int way = -1; way <= 1; way += 2) {
			wheel_show(s_minutes, 58);
			turn(s_minutes, way * detents, 200);
			CHECK_EQ(value(s_minutes), (58 + way * brings[detents] + 60) % 60);
			CHECK_EQ(s_seen.changes, (unsigned)brings[detents]);
			CHECK_EQ(s_seen.pulses, (unsigned)brings[detents]);
			check_together();
		}
	}
	/* Slowly it never stands still between two detents */
	wheel_show(s_minutes, 0);
	turn(s_minutes, 12, 240);
	CHECK_EQ(value(s_minutes), 8);
	CHECK(s_seen.frames > 50);
	CHECK(s_seen.still * 10 <= s_seen.frames);
	check_together();
	/* Fast there are more options to a detent, and fewer pulses, evenly */
	wheel_show(s_minutes, 0);
	turn(s_minutes, 24, 40);
	CHECK(value(s_minutes) >= 26 && value(s_minutes) <= 36);
	CHECK(s_seen.pulses >= 9 && s_seen.pulses <= 16);
	check_together();
}

/* The end of a wheel that does not go round is felt once; the options go a little past it, and
 * come back */
static void check_end(void)
{
	int32_t rest, past = 0;

	CHECK(lv_obj_has_state(s_five, LV_STATE_FOCUSED));
	wheel_show(s_five, 3);
	turn(s_five, 1, 200);
	CHECK_EQ(value(s_five), 4);
	CHECK_EQ(s_seen.pulses, 1);
	rest = lv_obj_get_style_y(lv_obj_get_child(s_five, 0), LV_PART_MAIN);
	start(s_five);
	CHECK(gui_crown_turn(s_page, 1, 4));
	for (unsigned t = 0; t < 2000 && wheel_moving(s_five); t += 5) {
		osal_sleep_ms(5);
		gui_step();
		past = LV_MAX(past,
			      rest - lv_obj_get_style_y(lv_obj_get_child(s_five, 0), LV_PART_MAIN));
		CHECK_EQ(value(s_five), 4);
	}
	CHECK(past > 2 && past < 26);
	CHECK_EQ(lv_obj_get_style_y(lv_obj_get_child(s_five, 0), LV_PART_MAIN), rest);
	end(s_five);
	CHECK_EQ(s_seen.pulses, 1);
	turn(s_five, 2, 200);
	CHECK_EQ(s_seen.pulses, 0);
	turn(s_five, -1, 200);
	CHECK_EQ(value(s_five), 3);
	CHECK_EQ(s_seen.pulses, 1);
}

static void point(int32_t x, int32_t y, bool down)
{
	gui_pointer_report(s_pointer, x, y, down);
	lv_indev_read(s_indev);
	gui_step();
}

/* A finger from the middle of a wheel by so far in so many ms, held there or not as it lifts */
static void finger(lv_obj_t *picker, int32_t dx, int32_t dy, uint32_t ms, uint32_t hold)
{
	lv_area_t a;
	int32_t x, y;

	lv_obj_update_layout(picker);
	lv_obj_get_coords(picker, &a);
	x = (a.x1 + a.x2) / 2;
	y = (a.y1 + a.y2) / 2;
	start(picker);
	point(x, y, true);
	for (uint32_t t = 10; t <= ms; t += 10) {
		osal_sleep_ms(10);
		point(x + dx * (int32_t)t / (int32_t)ms, y + dy * (int32_t)t / (int32_t)ms, true);
		look(picker, false);
	}
	osal_sleep_ms(hold);
	point(x + dx, y + dy, false);
	end(picker);
}

static void check_finger(void)
{
	lv_area_t a;
	int32_t x, y;

	/* A finger's width brings one option, not two, and is felt */
	wheel_show(s_minutes, 19);
	finger(s_minutes, 0, -40, 160, 120);
	CHECK_EQ(value(s_minutes), 20);
	CHECK_EQ(s_seen.pulses, 1);
	check_together();
	finger(s_minutes, 0, 92, 300, 120);
	CHECK_EQ(value(s_minutes), 18);
	/* A flick goes on for an option or two, a throw for more, and both end on an option */
	wheel_show(s_minutes, 19);
	finger(s_minutes, 0, -30, 60, 0);
	CHECK(value(s_minutes) >= 20 && value(s_minutes) <= 21);
	wheel_show(s_minutes, 0);
	finger(s_minutes, 0, 150, 100, 0);
	CHECK(value(s_minutes) >= 30 && value(s_minutes) <= 54);
	CHECK(s_seen.pulses >= 3);
	check_together();
	/* To the side it is neither a tap nor a turn */
	wheel_show(s_minutes, 19);
	finger(s_minutes, 60, 0, 100, 0);
	CHECK_EQ(value(s_minutes), 19);
	CHECK_EQ(s_seen.changes, 0);
	/* A finger that is taken away, as by a page it drags, leaves no option half way */
	start(s_minutes);
	lv_obj_get_coords(s_minutes, &a);
	for (int i = 0; i <= 6; i++) {
		point((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2 + 8 * i, true);
		osal_sleep_ms(10);
	}
	CHECK(wheel_moving(s_minutes));
	lv_indev_reset(s_indev, NULL);
	lv_indev_wait_release(s_indev);
	point((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2 + 48, false);
	end(s_minutes);
	CHECK_EQ(value(s_minutes), 18);
	wheel_show(s_minutes, 19);
	/* A tap brings the option under it */
	lv_obj_get_coords(s_minutes, &a);
	x = (a.x1 + a.x2) / 2;
	y = (a.y1 + a.y2) / 2 +
	    lv_font_get_line_height(lv_obj_get_style_text_font(s_minutes, LV_PART_MAIN));
	start(s_minutes);
	point(x, y, true);
	osal_sleep_ms(40);
	point(x, y, false);
	end(s_minutes);
	CHECK_EQ(value(s_minutes), 20);
	/* A finger stops a throw where it is, and the crown has no say while it is down */
	wheel_show(s_minutes, 0);
	start(s_minutes);
	CHECK(gui_crown_turn(s_page, 10, 40));
	for (int i = 0; i < 20; i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	CHECK(wheel_moving(s_minutes));
	point(x, (a.y1 + a.y2) / 2, true);
	CHECK(!wheel_moving(s_minutes));
	s_seen.option = value(s_minutes);
	CHECK(gui_crown_turn(s_page, 5, 20));
	CHECK(!wheel_moving(s_minutes));
	osal_sleep_ms(100);
	point(x, (a.y1 + a.y2) / 2, false);
	end(s_minutes);
	CHECK(abs(value(s_minutes) - s_seen.option) <= 1);
}

void test_wheel(void)
{
	s_pointer = gui_pointer_create(lv_display_get_default());
	s_indev = s_pointer ? gui_pointer_indev(s_pointer) : NULL;
	CHECK(s_indev != NULL);
	CHECK_EQ(test_component(PAGE, "S:test/xml/wheel.xml"), 0);
	s_page = loader_create(lv_screen_active(), PAGE);
	CHECK(s_page != NULL);
	if (!s_page || !s_indev)
		return;
	s_minutes = lv_obj_find_by_name(s_page, "minutes");
	s_five = lv_obj_find_by_name(s_page, "five");
	CHECK(s_minutes && s_five);
	if (s_minutes && s_five) {
		check_crown();
		check_finger();
		finger(s_five, 0, 0, 20, 20);
		check_end();
	}
	lv_obj_delete(s_page);
	loader_component_drop(PAGE);
}
