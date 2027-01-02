// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the heart that beats. Its time (gui/heartbeat.h): as many beats as the rates make,
 * none left out and none twice when the rate changes, and nothing that jumps. Its picture against a
 * slow and exact drawing of the same arcs. And the element of a page: what it draws again, when it
 * asks for frames, when a timer is enough and when nothing goes on.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/heartbeat.h"
#include "gui/motion.h"
#include "loader/loader.h"
#include "widgets/heart_shape.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- its time */

/* So many ms on with a rate, looked at each ms. Beats that began are counted in all */
static uint32_t s_now, s_began;
static int32_t s_swell;

static void beat_for(struct heartbeat *h, uint32_t ms, int32_t most)
{
	for (; ms > 0; ms--) {
		uint32_t before = heartbeat_at(h, s_now).phase;
		struct heartbeat_now at = heartbeat_at(h, ++s_now);

		s_began += at.phase < before;
		/* Nowhere does it go faster than the steepest part of a curve at that rate */
		if (abs(at.swell - s_swell) > most) {
			printf("  FAIL: from %d to %d within a ms at %u\n", (int)s_swell,
			       (int)at.swell, (unsigned)s_now);
			test_failures++;
		}
		s_swell = at.swell;
	}
}

static void check_time(void)
{
	static const uint16_t rates[] = { 60, 61, 180, 45, 200, 199, 72, 220, 40 };
	struct heartbeat h = { 0 };
	struct heartbeat_now at;
	double beats = 0;

	/* At rest for good, whenever */
	CHECK(!heartbeat_at(&h, 5).beats_on && !heartbeat_at(&h, 5).swell);
	heartbeat_set(&h, 1000, 0);
	CHECK(!heartbeat_at(&h, 2000).beats_on);

	/* A beat a second: at once, largest at its 160th ms, at rest from the 540th on */
	heartbeat_set(&h, 1000, 60);
	at = heartbeat_at(&h, 1000);
	CHECK(at.beats_on && at.phase == 0 && at.swell == 0 && at.rest_ms == 0);
	CHECK(heartbeat_at(&h, 1160).swell > HEARTBEAT_ONE * 99 / 100);
	CHECK(heartbeat_at(&h, 1350).swell > HEARTBEAT_ONE * 4 / 10);
	CHECK(heartbeat_at(&h, 1350).swell < HEARTBEAT_ONE * 6 / 10);
	at = heartbeat_at(&h, 1541);
	/* No earlier than it begins, and a ms late at the most */
	CHECK(at.swell == 0 && (at.rest_ms == 459 || at.rest_ms == 460));
	CHECK(heartbeat_at(&h, 1999).rest_ms >= 1 && heartbeat_at(&h, 1999).rest_ms <= 2);
	at = heartbeat_at(&h, 2000);
	CHECK(at.phase == 0 && at.beats == 1 && at.rest_ms == 0);
	/* Half an hour on it is still to the ms */
	CHECK_EQ(heartbeat_at(&h, 1000 + 1800000).beats, 1800);
	CHECK_EQ(heartbeat_at(&h, 1000 + 1800000).phase, 0);

	/* Rates that change at any moment of a beat, over the end of the clock: as many beats as
	 * they make, and never a jump */
	memset(&h, 0, sizeof(h));
	s_now = UINT32_MAX - 20000;
	s_began = 0;
	s_swell = 0;
	for (unsigned i = 0; i < 90; i++) {
		uint16_t rate = rates[i % DC_ARRAY_SIZE(rates)];
		uint32_t ms = 137 + i * 53 % 1900;

		heartbeat_set(&h, s_now, rate);
		CHECK(abs(heartbeat_at(&h, s_now).swell - s_swell) <= 2);
		beat_for(&h, ms, HEARTBEAT_ONE * 3 / 2 * rate / 60 / 160 + 200);
		beats += (double)rate * ms / 60000;
	}
	CHECK(fabs(s_began - beats) < 1.01);

	/* The same again, each time, moves nothing */
	at = heartbeat_at(&h, s_now);
	heartbeat_set(&h, s_now, rates[8]);
	CHECK_EQ(heartbeat_at(&h, s_now).phase, at.phase);
}

/* To rest: the beat it is in to its end, and no other */
static void check_end(void)
{
	struct heartbeat h = { 0 };

	heartbeat_set(&h, 0, 60);
	heartbeat_set(&h, 200, 0);
	CHECK(heartbeat_at(&h, 200).swell > HEARTBEAT_ONE / 2);
	CHECK(heartbeat_at(&h, 300).swell > 0 && heartbeat_at(&h, 300).beats_on);
	CHECK(!heartbeat_at(&h, 541).beats_on);
	CHECK(!heartbeat_at(&h, 1100).beats_on && !heartbeat_at(&h, 1100).swell);
	/* Said twice it is the same */
	heartbeat_set(&h, 300, 0);
	CHECK(heartbeat_at(&h, 300).swell > 0);
	CHECK(!heartbeat_at(&h, 541).beats_on);
	/* A rate again before that: the beat goes on, and others follow */
	heartbeat_set(&h, 400, 60);
	CHECK(heartbeat_at(&h, 400).swell > 0);
	CHECK(heartbeat_at(&h, 1100).swell > 0);
	/* In its rest it is over at once */
	heartbeat_set(&h, 1700, 0);
	CHECK(!heartbeat_at(&h, 1700).beats_on);
	/* And from rest it begins anew */
	heartbeat_set(&h, 1900, 120);
	CHECK_EQ(heartbeat_at(&h, 1900).phase, 0);
	CHECK(heartbeat_at(&h, 1900).beats_on);
}

/* ---------------------------------------------------------------- its picture */

#define SIDE 128

static uint16_t s_whole[SIDE * SIDE], s_parts[SIDE * SIDE];

static void paint(const struct heart_shape *s, uint16_t *to, int32_t x1, int32_t y1, int32_t x2,
		  int32_t y2)
{
	struct heart_box box = { x1 - SIDE / 2, y1 - SIDE / 2, x2 - SIDE / 2, y2 - SIDE / 2 };

	heart_shape_paint(s, to + y1 * SIDE + x1, SIDE, &box);
}

/* How far outside the same arcs a point is, in px: the nearest one's, by the lines between them */
static double exact(const struct heart_shape *s, double x, double y)
{
	const struct heart_arc *arcs[] = { &s->lobe, &s->side, &s->tip }, *a = arcs[1];
	double bx = s->side.x / 64.0, by = s->side.y / 64.0;
	double at = atan2(y - by, x - bx);

	if (at > atan2(s->lobe.y / 64.0 - by, s->lobe.x / 64.0 - bx))
		a = arcs[0];
	else if (at < atan2(s->tip.y / 64.0 - by, s->tip.x / 64.0 - bx))
		a = arcs[2];
	return hypot(x - a->x / 64.0, y - a->y / 64.0) - a->r / 64.0;
}

static void check_shape(int32_t width)
{
	struct heart_shape s;
	struct heart_box box;
	unsigned wrong = 0, edge = 0, ragged = 0;
	uint32_t first = 0, last = 0, left = 0, right = 0;

	heart_shape_size(&s, width);
	heart_shape_color(&s, 0xffffff);
	box = heart_shape_box(&s);
	CHECK(box.x1 == -box.x2 - 1);
	memset(s_whole, 0x55, sizeof(s_whole));
	paint(&s, s_whole, 0, 0, SIDE - 1, SIDE - 1);
	for (int y = 0; y < SIDE; y++) {
		for (int x = 0; x < SIDE; x++) {
			uint32_t ink = s_whole[y * SIDE + x] >> 5 & 63;
			double d = exact(&s, fabs(x - SIDE / 2 + 0.5), SIDE / 2 - y - 0.5);
			double want = 63 * (d > 0.5 ? 0 : d < -0.5 ? 1 : 0.5 - d);
			bool in = x - SIDE / 2 >= box.x1 && x - SIDE / 2 <= box.x2 &&
				  y - SIDE / 2 >= box.y1 && y - SIDE / 2 <= box.y2;

			wrong += fabs(ink - want) > 3 || (ink && !in);
			edge += ink > 0 && ink < 63;
			/* The left half is the right one */
			ragged += s_whole[y * SIDE + x] != s_whole[y * SIDE + SIDE - 1 - x];
			if (y - SIDE / 2 == box.y1)
				first |= ink;
			if (y - SIDE / 2 == box.y2)
				last |= ink;
			if (x - SIDE / 2 == box.x1)
				left |= ink;
			if (x - SIDE / 2 == box.x2)
				right |= ink;
		}
	}
	CHECK_EQ(wrong, 0);
	CHECK_EQ(ragged, 0);
	CHECK(edge > 100);
	/* The box is no larger than it has to be, to what a level of ink shows */
	if (width % HEART_PX == 0)
		CHECK(first && last && left && right);

	/* In whatever parts it is drawn it is the same */
	memset(s_parts, 0xaa, sizeof(s_parts));
	paint(&s, s_parts, 0, 0, 40, SIDE - 1);
	paint(&s, s_parts, 41, 0, SIDE - 1, 30);
	paint(&s, s_parts, 41, 31, 64, SIDE - 1);
	paint(&s, s_parts, 65, 31, SIDE - 1, SIDE - 1);
	CHECK(!memcmp(s_whole, s_parts, sizeof(s_whole)));
}

static void check_picture(void)
{
	struct heart_shape s;
	struct heart_box box;
	uint32_t t;

	for (int32_t width = 60 * HEART_PX; width <= 120 * HEART_PX; width += 7 * HEART_PX + 13)
		check_shape(width);
	check_shape(104 * HEART_PX);
	check_shape(87 * HEART_PX + 16);

	/* An instruction is a ns here: what a frame takes, for the design's table */
	heart_shape_size(&s, 104 * HEART_PX);
	box = heart_shape_box(&s);
	t = osal_time_ms();
	for (unsigned i = 0; i < 100; i++)
		heart_shape_paint(&s, s_whole, SIDE, &box);
	printf("  %d x %d px, %u instructions\n", (int)(box.x2 - box.x1 + 1),
	       (int)(box.y2 - box.y1 + 1), (unsigned)((osal_time_ms() - t) * 10000));
}

/* ---------------------------------------------------------------- the element */

static lv_area_t s_dirty;
static unsigned s_marks;
static uint64_t s_px;
static bool s_rendering;

static void on_render(lv_event_t *e)
{
	s_rendering = lv_event_get_code(e) == LV_EVENT_RENDER_START;
}

/* LVGL asks for the size of a part of its buffer in the same way, while it draws */
static void on_dirty(lv_event_t *e)
{
	const lv_area_t *a = lv_event_get_param(e);

	if (s_rendering)
		return;
	s_px += lv_area_get_size(a);
	if (s_marks++ == 0)
		s_dirty = *a;
	else
		s_dirty = (lv_area_t){ LV_MIN(s_dirty.x1, a->x1), LV_MIN(s_dirty.y1, a->y1),
				       LV_MAX(s_dirty.x2, a->x2), LV_MAX(s_dirty.y2, a->y2) };
}

/* Turns of the gui for so long: how many frames were drawn */
static unsigned turns(uint32_t ms)
{
	uint32_t began = osal_time_ms();
	unsigned frames = frames_drawn();

	s_marks = 0;
	s_px = 0;
	while (osal_time_ms() - began < ms) {
		lv_timer_handler();
		osal_sleep_ms(1);
	}
	return frames_drawn() - frames;
}

#define FRAMES(ms) ((ms) / CONFIG_LV_DEF_REFR_PERIOD)

/* Timers of LVGL's that run */
static unsigned timers(void)
{
	unsigned n = 0;

	for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t))
		n += !lv_timer_get_paused(t);
	return n;
}

static void check_element(void)
{
	lv_display_t *disp = lv_display_get_default();
	lv_subject_t *rate = lv_subject_create(LV_SUBJECT_TYPE_INT);
	lv_obj_t *page, *heart;
	unsigned still, frames;
	uint32_t began;

	CHECK_EQ(test_component("t_heart_bad", "S:test/xml/heart_bad.xml"), 0);
	CHECK(loader_create(lv_screen_active(), "t_heart_bad") == NULL);
	loader_component_drop("t_heart_bad");

	CHECK_EQ(test_component("t_heart", "S:test/xml/heart.xml"), 0);
	CHECK_EQ(loader_subject("t_heart", "h.rate", rate), 0);
	page = loader_create(lv_screen_active(), "t_heart");
	CHECK(page != NULL);
	if (!page)
		return;
	heart = lv_obj_find_by_name(page, "heart");
	CHECK(!lv_obj_is_clickable(heart));
	turns(100);
	still = timers();
	/* At rest: no frame */
	CHECK_EQ(turns(1500), 0);

	/* A beat a second, the first at once. Frames for as long as it swells and shrinks, all
	 * within the element, and none while it waits for the next */
	lv_display_add_event_cb(disp, on_dirty, LV_EVENT_INVALIDATE_AREA, NULL);
	lv_display_add_event_cb(disp, on_render, LV_EVENT_RENDER_START, NULL);
	lv_display_add_event_cb(disp, on_render, LV_EVENT_RENDER_READY, NULL);
	began = osal_time_ms();
	lv_subject_set_int(rate, 60);
	frames = turns(560);
	CHECK(frames >= FRAMES(540) * 6 / 10 && frames <= FRAMES(540) + 2);
	CHECK(s_dirty.x1 >= 60 && s_dirty.x2 < 60 + 104);
	CHECK(s_dirty.y1 >= 40 && s_dirty.y2 < 40 + 96);
	/* It reaches as far as the element is wide, and is work that nothing waits for */
	CHECK_EQ(lv_area_get_width(&s_dirty), 104);
	CHECK(!gui_motion_busy());
	printf("  a beat: %u frames, %u px\n", frames, (unsigned)s_px);
	CHECK_EQ(turns(400), 0);
	CHECK_EQ(timers(), still + 1);
	CHECK(turns(began + 1300 - osal_time_ms()) >= FRAMES(300) * 6 / 10);

	/* Out of sight nothing goes on, neither frames nor a timer, and in sight again it is where
	 * it would have been: in the rest of a beat */
	lv_obj_set_hidden(page, true);
	turns(40);
	CHECK_EQ(turns(1500), 0);
	CHECK_EQ(timers(), still);
	while ((osal_time_ms() - began) % 1000 != 600)
		osal_sleep_ms(1);
	lv_obj_set_hidden(page, false);
	turns(60);
	CHECK_EQ(turns(300), 0);
	CHECK_EQ(timers(), still + 1);
	CHECK(turns(300) >= FRAMES(200) * 6 / 10);

	/* In the dark neither */
	gui_set_dark(true);
	turns(40);
	CHECK_EQ(turns(1500), 0);
	CHECK_EQ(timers(), still);
	gui_set_dark(false);
	lv_obj_invalidate(lv_screen_active());
	CHECK(turns(1000) >= FRAMES(540) * 6 / 10);

	/* No rate any more: to rest, and then nothing */
	lv_subject_set_int(rate, 0);
	turns(600);
	CHECK_EQ(turns(1500), 0);
	CHECK_EQ(timers(), still);

	/* Deleted while it waits */
	lv_subject_set_int(rate, 60);
	turns(700);
	CHECK_EQ(timers(), still + 1);
	lv_obj_delete(page);
	turns(40);
	CHECK_EQ(timers(), still);
	lv_display_remove_event_cb_with_user_data(disp, on_dirty, NULL);
	lv_display_remove_event_cb_with_user_data(disp, on_render, NULL);
	loader_component_drop("t_heart");
}

void test_heart(void)
{
	check_time();
	check_end();
	check_picture();
	check_element();
}
