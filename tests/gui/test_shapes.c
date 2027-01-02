// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: values as shapes (docs/architecture/ui-format.md): what a Gauge and a Bars show of a
 * value and a series, also of one that is past its ends and of a maximum of 0, how a Gauge gets
 * there, and that no more is drawn again than has changed, and no less. What is looked at is what
 * the panel has been sent.
 */
#include "harness.h"

#include "bind/bind.h"
#include "gui/compositor.h"
#include "gui/gui.h"
#include "gui/still.h"
#include "loader/loader.h"
#include "loader/shape.h"

#include "datacenter/topics/topics.h"

#include <stdlib.h>
#include <string.h>

#define PAGE	 "t_shapes"
#define SIDE	 240
#define GREEN	 0x00ff00
#define TRACK	 0x303030
#define RED	 0xff0000
#define BLUE	 0x0000ff
#define SLACK_MS 90
/* Long enough for a frame, and much less than any motion */
#define SEEN_MS 40

/* All that has been drawn, as the panel has it */
static lv_draw_buf_t *s_panel;
static lv_obj_t *s_page;
static struct test_shapes s_values;
/* What LVGL was told to draw again since the last look */
static lv_area_t s_told;
static unsigned s_notified;

static void flushed(lv_event_t *e)
{
	const lv_area_t *area = lv_event_get_param(e);
	const lv_draw_buf_t *from = lv_display_get_buf_active(lv_event_get_user_data(e));

	for (int32_t y = area->y1; y <= area->y2; y++)
		memcpy(lv_draw_buf_goto_xy(s_panel, (uint32_t)area->x1, (uint32_t)y),
		       lv_draw_buf_goto_xy(from, 0, (uint32_t)(y - area->y1)),
		       (size_t)lv_area_get_width(area) * 2);
}

static void told(lv_event_t *e)
{
	const lv_area_t *area = lv_event_get_param(e);

	/* LVGL asks by this event how many rows it may draw at once, too: of a px in the corner */
	if (area->x2 == 0)
		return;
	if (s_told.x1 > s_told.x2)
		s_told = *area;
	s_told.x1 = LV_MIN(s_told.x1, area->x1);
	s_told.y1 = LV_MIN(s_told.y1, area->y1);
	s_told.x2 = LV_MAX(s_told.x2, area->x2);
	s_told.y2 = LV_MAX(s_told.y2, area->y2);
}

static void forget(void)
{
	s_told = (lv_area_t){ 1, 1, 0, 0 };
}

static void run_for(uint32_t ms)
{
	uint32_t from = osal_time_ms();

	do {
		gui_step();
		osal_sleep_ms(4);
	} while (osal_time_ms() - from < ms);
	gui_step();
}

static void publish(void)
{
	CHECK_EQ(dc_publish(&test_shapes, &s_values, sizeof(s_values)), DC_OK);
}

static bool is(int32_t x, int32_t y, uint32_t color)
{
	const uint16_t *px = lv_draw_buf_goto_xy(s_panel, (uint32_t)x, (uint32_t)y);

	return *px == lv_color_to_u16(lv_color_hex(color));
}

static lv_area_t place(const char *name)
{
	lv_obj_t *obj = lv_obj_find_by_name(s_page, name);
	lv_area_t area = { 0 };

	CHECK(obj != NULL);
	if (obj)
		lv_obj_get_coords(obj, &area);
	return area;
}

/* How much of a bar has a color, along its middle, and whether that is all at the start of it */
static int32_t filled(const char *name)
{
	lv_area_t a = place(name);
	bool up = lv_area_get_height(&a) > lv_area_get_width(&a);
	int32_t all = up ? lv_area_get_height(&a) : lv_area_get_width(&a), n = 0;

	for (int32_t i = 0; i < all; i++) {
		int32_t x = up ? (a.x1 + a.x2) / 2 : a.x1 + i,
			y = up ? a.y2 - i : (a.y1 + a.y2) / 2;

		/* The first px of a dot is only a part of one */
		if (!is(x, y, GREEN))
			continue;
		CHECK(n == i || i == 1);
		n = i + 1;
	}
	return n;
}

/* Whether the middle of a ring's line has a color so many degrees from the top, clockwise */
static bool ring_is(int32_t degrees, uint32_t color)
{
	lv_area_t a = place("ring");
	int32_t r = lv_area_get_width(&a) / 2 - 6;

	return is(a.x1 + lv_area_get_width(&a) / 2 + r * lv_trigo_sin((int16_t)degrees) / 32767,
		  a.y1 + lv_area_get_height(&a) / 2 - r * lv_trigo_cos((int16_t)degrees) / 32767,
		  color);
}

/* How far round a ring is filled, by steps of 5 degrees, with the round end, which is 8 of them */
static int32_t filled_round(void)
{
	int32_t n = 0;

	while (n < 360 && ring_is(n, GREEN))
		n += 5;
	return n;
}

/* What the panel has is what the page would be, drawn as a whole: nothing that has changed was
 * left out */
static void check_whole_at(int line)
{
	lv_draw_buf_t *want = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
	int bad = 0;

	CHECK(want != NULL);
	for (uint32_t y = 0; want && y < SIDE; y++)
		bad += memcmp(lv_draw_buf_goto_xy(want, 0, y), lv_draw_buf_goto_xy(s_panel, 0, y),
			      SIDE * 2) != 0;
	if (bad)
		printf("  %d rows differ, line %d\n", bad, line);
	CHECK_EQ(bad, 0);
	if (want)
		lv_draw_buf_destroy(want);
}
#define check_whole() check_whole_at(__LINE__)

static bool open(const char *path)
{
	static const struct dc_topic *const topics[] = { &test_shapes };

	CHECK_EQ(test_component(PAGE, path), 0);
	CHECK_EQ(bind_app(PAGE, "test", topics, DC_ARRAY_SIZE(topics)), 0);
	s_page = loader_create(lv_screen_active(), PAGE);
	bind_sync();
	return s_page != NULL;
}

static void shut(void)
{
	if (s_page)
		lv_obj_delete(s_page);
	s_page = NULL;
	bind_sync();
	bind_drop(PAGE);
	loader_component_drop(PAGE);
}

/* ------------------------------------------------------------------ the binding of a series */

static void notified(lv_observer_t *o, lv_subject_t *s)
{
	LV_UNUSED(o);
	LV_UNUSED(s);
	s_notified++;
}

/* A page with a binding that its value does not allow is not built, and one with a value there is
 * none of */
static void check_wrong(void)
{
	static const char *const pages[] = {
		"S:test/xml/series_label.xml", "S:test/xml/series_text.xml",
		"S:test/xml/series_when.xml",  "S:test/xml/series_gauge.xml",
		"S:test/xml/series_bars.xml",  "S:test/xml/series_most.xml",
		"S:test/xml/series_mark.xml",  "S:test/xml/series_none.xml",
		"S:test/xml/series_from.xml",  "S:test/xml/series_few.xml",
	};

	for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
		if (open(pages[i]))
			printf("  %s\n", pages[i]);
		CHECK(s_page == NULL);
		shut();
	}
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 0);
	CHECK_EQ(subscribers(&test_shapes), 0);
}

/* The values of a series are where they always were, and whoever watches them is told once they are
 * others */
static void check_series(void)
{
	const struct bind_series *series = NULL;
	lv_observer_t *watch;
	lv_subject_t *hours;

	if (!open("S:test/xml/shapes.xml"))
		return;
	CHECK_EQ(subscribers(&test_shapes), 1);
	hours = loader_subject_find(PAGE, "shapes.hours");
	if (hours)
		series = bind_series(hours);
	CHECK(series != NULL);
	CHECK(bind_series(loader_subject_find(PAGE, "shapes.value")) == NULL);
	CHECK(bind_series(loader_subject_find(NULL, "phone/music.title")) == NULL);
	if (series) {
		CHECK_EQ(series->count, TEST_HOURS);
		watch = lv_subject_add_observer(hours, notified, NULL);
		s_notified = 0;
		s_values.hours[3] = 700;
		publish();
		gui_step();
		CHECK_EQ(s_notified, 1);
		CHECK(bind_series(hours) == series);
		CHECK_EQ(series->values[3], 700);
		/* Another field of the topic is not the series' */
		s_values.value++;
		publish();
		gui_step();
		CHECK_EQ(s_notified, 1);
		/* Nor is the same again, and of two at once the last one counts */
		publish();
		gui_step();
		CHECK_EQ(s_notified, 1);
		s_values.hours[TEST_HOURS - 1] = 65535;
		publish();
		s_values.hours[TEST_HOURS - 1] = 3;
		publish();
		gui_step();
		CHECK_EQ(s_notified, 2);
		CHECK_EQ(series->values[TEST_HOURS - 1], 3);
		lv_observer_remove(watch);
	}
	shut();
	CHECK_EQ(subscribers(&test_shapes), 0);
}

/* ------------------------------------------------------------------ a Gauge */

static void check_bars_of(int32_t value, int32_t bar, int32_t cut, int32_t up)
{
	s_values.value = value;
	publish();
	run_for(340);
	CHECK_EQ(filled("bar"), bar);
	CHECK_EQ(filled("bare"), bar);
	CHECK_EQ(filled("jump"), bar);
	CHECK_EQ(filled("cut"), cut);
	CHECK_EQ(filled("up"), up);
	check_whole();
}

/* Between its ends a value is where it belongs, and past one of them at that end. Without anything
 * between the ends there is nothing */
static void check_values(void)
{
	s_values = (struct test_shapes){ .value = 0, .most = 200 };
	publish();
	if (!open("S:test/xml/shapes.xml"))
		return;
	run_for(20);
	CHECK_EQ(filled("bar"), 0);
	CHECK_EQ(filled("cut"), 50);
	check_bars_of(50, 50, 75, 25);
	check_bars_of(99, 99, 99, 49);
	check_bars_of(100, 100, 100, 50);
	check_bars_of(150, 100, 100, 75);
	check_bars_of(INT32_MAX, 100, 100, 100);
	/* The least there is of something is a dot, and the most of not all leaves one */
	check_bars_of(1, 1, 51, 1);
	check_bars_of(0, 0, 50, 0);
	check_bars_of(-99, 0, 1, 0);
	check_bars_of(-100, 0, 0, 0);
	check_bars_of(INT32_MIN, 0, 0, 0);
	/* What is not filled has the color of the track, or none at all */
	CHECK(is(60, 12, TRACK) && is(60, 72, 0x000000));
	/* A maximum from a subject may change, and may be none */
	check_bars_of(50, 50, 75, 25);
	s_values.most = 50;
	check_bars_of(50, 50, 75, 100);
	CHECK_EQ(filled_round(), 360);
	s_values.most = 0;
	check_bars_of(50, 50, 75, 0);
	CHECK_EQ(filled_round(), 0);
	s_values.most = -40;
	check_bars_of(50, 50, 75, 0);
	s_values.most = INT32_MAX;
	check_bars_of(INT32_MAX, 100, 100, 100);
	shut();
}

/* A straight end for a bar with corners, a round one for a capsule */
static void check_ends(void)
{
	s_values = (struct test_shapes){ .value = 50, .most = 100 };
	publish();
	if (!open("S:test/xml/shapes.xml"))
		return;
	run_for(20);
	CHECK(is(10 + 74, 24, GREEN) && is(10 + 74, 39, GREEN));
	CHECK(is(10 + 75, 24, TRACK) && is(10 + 75, 39, TRACK));
	CHECK(!is(10, 24, GREEN));
	CHECK(is(10 + 49, 11, GREEN) && !is(10 + 49, 4, GREEN));
	/* The dot of a small value is within the round end */
	s_values.value = 6;
	publish();
	run_for(340);
	CHECK(filled("bar") >= 5 && filled("bar") <= 6);
	for (int32_t y = 4; y < 20; y++)
		CHECK(!is(10, y, GREEN) || (y >= 9 && y <= 14));
	shut();
}

/* How a bar goes from one value to another: over so long, only ever that way, and at once without
 * a motion or where nobody sees it */
static void check_motion(void)
{
	uint32_t from, half = 0;
	int32_t was = 0, now;

	s_values = (struct test_shapes){ .value = 0, .most = 100 };
	publish();
	if (!open("S:test/xml/shapes.xml"))
		return;
	/* The ring is open by then */
	run_for(1100);
	s_values.value = 100;
	publish();
	gui_step();
	from = osal_time_ms();
	while (was < 100 && osal_time_ms() - from < 1000) {
		osal_sleep_ms(4);
		gui_step();
		now = filled("bar");
		CHECK(now >= was);
		was = now;
		if (!half && now >= 50)
			half = osal_time_ms() - from;
		/* Without a motion it is there with the first frame of the others */
		if (was)
			CHECK_EQ(filled("jump"), 100);
	}
	CHECK(half > 20 && half < 300);
	CHECK(osal_time_ms() - from > 200 && osal_time_ms() - from < 300 + SLACK_MS);
	check_whole();
	CHECK_EQ(filled_round(), 360);

	/* Turned round on its way it goes on from there */
	s_values.value = 0;
	publish();
	run_for(100);
	now = filled("bar");
	CHECK(now > 0 && now < 100);
	s_values.value = 100;
	publish();
	gui_step();
	CHECK(abs(filled("bar") - now) < 25);
	run_for(300 + SLACK_MS);
	CHECK_EQ(filled("bar"), 100);

	/* Hidden it is there at once, and shows so as it comes back */
	lv_obj_set_hidden(s_page, true);
	run_for(SEEN_MS);
	s_values.value = 30;
	publish();
	gui_step();
	lv_obj_set_hidden(s_page, false);
	run_for(SEEN_MS);
	CHECK_EQ(filled("bar"), 30);
	CHECK_EQ(filled_round(), 120);
	check_whole();
	/* Also from the middle of its way */
	s_values.value = 100;
	publish();
	run_for(60);
	CHECK(filled("bar") < 100);
	lv_obj_set_hidden(s_page, true);
	run_for(60);
	lv_obj_set_hidden(s_page, false);
	run_for(SEEN_MS);
	CHECK_EQ(filled("bar"), 100);
	check_whole();
	shut();
}

/* The ring is filled as far as its value goes, about both ends of its halves, which are drawn
 * apart, and has its track in the rest, but for the round ends */
static void check_halves(void)
{
	static const uint8_t values[] = { 1, 25, 48, 49, 50, 51, 53, 75, 97, 99, 100 };
	/* 6 px of a radius of 44 */
	const int32_t round = 9;

	s_values = (struct test_shapes){ .value = 0, .most = 100 };
	publish();
	if (!open("S:test/xml/shapes.xml"))
		return;
	run_for(1100);
	for (size_t i = 0; i < DC_ARRAY_SIZE(values); i++) {
		int32_t end = values[i] * 360 / 100;
		int bad = 0;

		s_values.value = values[i];
		publish();
		run_for(300 + SLACK_MS);
		for (int32_t at = 0; at < 360; at += 3) {
			if (at <= end)
				bad += !ring_is(at, GREEN);
			else if (at > end + round && at < 360 - round)
				bad += !ring_is(at, TRACK);
		}
		if (bad)
			printf("  at %d: %d points of the ring are wrong\n", values[i], bad);
		CHECK_EQ(bad, 0);
		/* Its round ends, the first always in the left half */
		CHECK(ring_is(end + 5 < 360 ? end + 5 : 359, GREEN));
		CHECK(ring_is(355, GREEN));
		check_whole();
	}
	shut();
}

/* A ring opens from empty, once, from the first time it is seen; and a picture of its page taken
 * before that has it empty, too */
static void check_opening(void)
{
	gui_surface_t before;
	uint32_t from;
	int32_t was = 0, now;
	const uint16_t *px;

	s_values = (struct test_shapes){ .value = 75, .most = 100 };
	publish();
	if (!open("S:test/xml/shapes.xml"))
		return;
	before = gui_capture(s_page, LV_COLOR_FORMAT_RGB565);
	CHECK(before != 0);
	if (before) {
		px = lv_draw_buf_goto_xy(gui_surface_image(before), 234, 54);
		CHECK_EQ(*px, lv_color_to_u16(lv_color_hex(TRACK)));
		gui_surface_put(before);
	}
	/* It waits for its page, however long that takes */
	lv_obj_set_hidden(s_page, true);
	run_for(300);
	lv_obj_set_hidden(s_page, false);
	for (unsigned frames = frames_drawn(); frames_drawn() == frames; osal_sleep_ms(1))
		gui_step();
	CHECK_EQ(filled_round(), 0);
	from = osal_time_ms();
	while (was < 280 && osal_time_ms() - from < 2000) {
		osal_sleep_ms(4);
		gui_step();
		now = filled_round();
		CHECK(now >= was);
		was = now;
	}
	CHECK_EQ(was, 280);
	CHECK(osal_time_ms() - from > 600 && osal_time_ms() - from < 900 + SLACK_MS);
	check_whole();
	/* Seen again it is as it was */
	lv_obj_set_hidden(s_page, true);
	run_for(20);
	lv_obj_set_hidden(s_page, false);
	run_for(SEEN_MS);
	CHECK_EQ(filled_round(), 280);
	/* A value that comes while it opens is where it goes to */
	shut();
	if (!open("S:test/xml/shapes.xml"))
		return;
	run_for(300);
	s_values.value = 25;
	publish();
	run_for(900);
	CHECK_EQ(filled_round(), 100);
	check_whole();
	shut();
}

/* All of the page but one element is out of sight, and that is at rest */
static void alone(const char *name)
{
	uint32_t n = lv_obj_get_child_count(s_page);

	for (uint32_t i = 0; i < n; i++) {
		lv_obj_t *obj = lv_obj_get_child(s_page, (int32_t)i);

		lv_obj_set_hidden(obj, obj != lv_obj_find_by_name(s_page, name));
	}
	run_for(400);
	forget();
}

static void check_told_at(int32_t x1, int32_t y1, int32_t x2, int32_t y2, int line)
{
	bool right = s_told.x1 == x1 && s_told.y1 == y1 && s_told.x2 == x2 && s_told.y2 == y2;

	if (!right)
		printf("  (%d, %d) to (%d, %d), line %d\n", (int)s_told.x1, (int)s_told.y1,
		       (int)s_told.x2, (int)s_told.y2, line);
	CHECK(right);
}
#define check_told(x1, y1, x2, y2) check_told_at(x1, y1, x2, y2, __LINE__)

/* What of a page is drawn again is what has changed, and nothing when nothing has */
static void check_drawn(void)
{
	lv_display_t *display = lv_display_get_default();
	unsigned frames;

	s_values = (struct test_shapes){ .value = 40, .most = 100, .hours = { 10, 20, 30 } };
	publish();
	if (!open("S:test/xml/shapes.xml"))
		return;
	run_for(1100);
	lv_display_add_event_cb(display, told, LV_EVENT_INVALIDATE_AREA, NULL);
	/* The same values again */
	forget();
	frames = frames_drawn();
	publish();
	run_for(100);
	CHECK(s_told.x1 > s_told.x2);
	CHECK_EQ(frames_drawn(), frames);
	/* One hour more: its column alone, from its round top up, 33 px to 50 px */
	alone("own");
	s_values.hours[0] = 15;
	publish();
	run_for(SEEN_MS);
	check_told(0, 220 - 50, 10, 219 - (33 - 4 - 1));
	check_whole();
	/* 70 px to 80 px of a bar with a straight end */
	alone("cut");
	s_values.value = 60;
	publish();
	run_for(400);
	check_told(10 + 70, 24, 10 + 79, 39);
	check_whole();
	/* 50 px to 40 px of a round one, and as far back as that is round */
	s_values.value = 50;
	publish();
	alone("bar");
	s_values.value = 40;
	publish();
	run_for(400);
	check_told(10 + 40 - 8 - 1, 4, 10 + 49, 19);
	check_whole();
	/* 144 to 176 degrees: the lowest part of the ring, on the right */
	alone("ring");
	s_values.value = 49;
	publish();
	run_for(400);
	CHECK(s_told.x1 > 175 && s_told.x2 < 230 && s_told.y1 > 75 && s_told.y2 <= 104);
	check_whole();
	/* The right half full, which has no track behind it from there on: all of the ring, once */
	alone("ring");
	s_values.value = 50;
	publish();
	run_for(400);
	check_told(140, 4, 239, 103);
	check_whole();
	alone("ring");
	s_values.value = 60;
	publish();
	run_for(400);
	CHECK(s_told.x1 > 140 && s_told.x2 < 205 && s_told.y1 > 75 && s_told.y2 <= 104);
	check_whole();
	lv_display_remove_event_cb_with_user_data(display, told, NULL);
	shut();
}

/* A bar like that of the volume, 8 px by 150 from the bottom up, by itself */
#define TALL 150

static void draw_tall(lv_event_t *e)
{
	shape_draw(lv_event_get_user_data(e), lv_event_get_layer(e));
}

/* The px of it that are filled, along its middle, after the frame that shows so much of it. The
 * edges of what is shorter than its round ends are soft: more than half of a px is one */
static int32_t tall_at(struct shape *s, int32_t part, int32_t to)
{
	lv_area_t a;
	int32_t n = 0;

	shape_show(s, part, to);
	lv_refr_now(NULL);
	lv_obj_get_coords(s->obj, &a);
	while (n < TALL && (*(uint16_t *)lv_draw_buf_goto_xy(s_panel, (uint32_t)(a.x1 + a.x2) / 2,
							     (uint32_t)(a.y2 - n)) >>
				    5 &
			    63) >= 32)
		n++;
	return n;
}

static int32_t px_of(int32_t quarters)
{
	return quarters * (SHAPE_WHOLE / 4) / TALL + (quarters > 0 && quarters < 4 * TALL);
}

/* On its way to an end a bar is there once less than a px is left, and that px is not left alone.
 * At rest so close to an end it is not there, and on its way to anywhere else neither. And whatever
 * it went from and to, the panel has it as if it had been drawn whole */
static void check_last_px(void)
{
	static const uint8_t places[] = { 0,   1,   2,	 3,   4,   5,	6,   7,	  8,
					  9,   10,  11,	 37,  75,  113, 139, 140, 141,
					  142, 143, 144, 145, 146, 147, 148, 149, 150 };
	struct shape s = { .up = true, .tracked = true };

	s.color = lv_color_hex(GREEN);
	s.track = lv_color_hex(TRACK);
	s.obj = lv_obj_create(lv_screen_active());
	CHECK(s.obj != NULL);
	if (!s.obj)
		return;
	shape_reset(s.obj);
	lv_obj_set_pos(s.obj, 101, 33);
	lv_obj_set_size(s.obj, 8, TALL);
	lv_obj_add_event_cb(s.obj, draw_tall, LV_EVENT_DRAW_MAIN, &s);
	for (int32_t i = 1; i <= 12; i++) {
		int32_t part = px_of(i), px = LV_MAX((i + 2) / 4, 1);

		CHECK_EQ(tall_at(&s, part, 0), i < 4 ? 0 : px);
		CHECK_EQ(tall_at(&s, part, part), px);
		CHECK_EQ(tall_at(&s, part, SHAPE_WHOLE / 2), px);
		CHECK_EQ(tall_at(&s, SHAPE_WHOLE - part, SHAPE_WHOLE), TALL - (i < 4 ? 0 : px));
		CHECK_EQ(tall_at(&s, SHAPE_WHOLE - part, SHAPE_WHOLE - part), TALL - px);
		CHECK_EQ(tall_at(&s, SHAPE_WHOLE - part, SHAPE_WHOLE / 2), TALL - px);
	}
	for (size_t i = 0; i < DC_ARRAY_SIZE(places); i++) {
		for (size_t k = 0; k < DC_ARRAY_SIZE(places); k++) {
			CHECK_EQ(tall_at(&s, px_of(4 * places[i]), px_of(4 * places[i])),
				 places[i]);
			CHECK_EQ(tall_at(&s, px_of(4 * places[k]), px_of(4 * places[k])),
				 places[k]);
			check_whole();
		}
	}
	lv_obj_delete(s.obj);
	lv_refr_now(NULL);
}

/* ------------------------------------------------------------------ Bars */

/* A column's height: how much of it has its color from the bottom up, or minus that of a stub */
static int32_t column(const char *name, int i)
{
	lv_area_t a = place(name);
	int32_t x = a.x1 + i * 15 + 5, n = 0;
	uint32_t color = is(x, a.y2, BLUE) ? BLUE : RED;

	/* The line goes across it */
	for (int32_t y = a.y2; y >= a.y1; y--) {
		const uint16_t *px = lv_draw_buf_goto_xy(s_panel, (uint32_t)x, (uint32_t)y);

		if (color == RED ? *px >> 11 == 31 : is(x, y, color))
			n = a.y2 - y + 1;
	}
	return color == BLUE ? -n : n;
}

/* The row of the line across, from the bottom, as seen between two columns; 0 for none */
static int32_t line_of(const char *name)
{
	lv_area_t a = place(name);

	for (int32_t y = a.y2; y >= a.y1; y--) {
		for (int32_t x = a.x1 + 11; x < a.x1 + 15; x++) {
			if (!is(x, y, 0x000000))
				return a.y2 - y + 1;
		}
	}
	return 0;
}

struct heights {
	int32_t of[TEST_HOURS];
};

static void check_columns_at(const char *name, struct heights heights, int line)
{
	for (int i = 0; i < TEST_HOURS; i++) {
		int32_t now = column(name, i);

		if (now != heights.of[i])
			printf("  %s: column %d is %d, not %d, line %d\n", name, i, (int)now,
			       (int)heights.of[i], line);
		CHECK_EQ(now, heights.of[i]);
	}
	/* Between them there is nothing, but for the line */
	CHECK(is(place(name).x1 + 12, place(name).y2, 0x000000) || line_of(name) == 1);
}
#define check_columns(name, ...) \
	check_columns_at(name, (struct heights){ { __VA_ARGS__ } }, __LINE__)

static void check_bars(void)
{
	s_values = (struct test_shapes){
		.most = 100,
		.hours = { 0, 100, 50, 25, 1, 200, 0, 10 },
	};
	publish();
	if (!open("S:test/xml/shapes.xml"))
		return;
	run_for(20);
	/* The highest is full; the least is higher than its round top, and none has a stub */
	check_columns("own", -4, 50, 25, 13, 5, 100, -4, 5);
	CHECK_EQ(line_of("own"), 0);
	/* Up to a maximum, past which nothing goes, and no stub without a color for it */
	check_columns("held", 0, 100, 50, 25, 1, 100, 0, 10);
	CHECK_EQ(line_of("held"), 50);
	check_whole();

	/* A line above every entry has room, in a Bars without a maximum of its own */
	s_values.mark = 400;
	publish();
	run_for(SEEN_MS);
	check_columns("own", -4, 25, 13, 6, 5, 50, -4, 5);
	CHECK(line_of("own") >= 98);
	check_whole();
	/* One above the maximum is not there */
	s_values.mark = 0;
	s_values.most = 40;
	publish();
	run_for(SEEN_MS);
	check_columns("own", -4, 50, 25, 13, 5, 100, -4, 5);
	CHECK_EQ(line_of("own"), 0);
	check_columns("held", 0, 100, 100, 63, 3, 100, 0, 25);
	CHECK_EQ(line_of("held"), 0);
	check_whole();
	/* Up to 0 every entry is as one of 0, and so is one of a series of zeros */
	s_values.most = 0;
	publish();
	run_for(SEEN_MS);
	check_columns("held", 0, 0, 0, 0, 0, 0, 0, 0);
	s_values.most = -5;
	memset(s_values.hours, 0, sizeof(s_values.hours));
	publish();
	run_for(SEEN_MS);
	check_columns("own", -4, -4, -4, -4, -4, -4, -4, -4);
	check_columns("held", 0, 0, 0, 0, 0, 0, 0, 0);
	check_whole();
	/* The highest there can be, and a mark that is no value */
	s_values.most = INT32_MAX;
	s_values.mark = INT32_MIN;
	s_values.hours[0] = 65535;
	s_values.hours[7] = 32768;
	publish();
	run_for(SEEN_MS);
	check_columns("own", 100, -4, -4, -4, -4, -4, -4, 50);
	CHECK_EQ(line_of("own"), 0);
	check_columns("held", 1, 0, 0, 0, 0, 0, 0, 1);
	check_whole();
	/* Another size stands as if it had always had it */
	lv_obj_set_height(lv_obj_find_by_name(s_page, "own"), 60);
	run_for(SEEN_MS);
	check_columns("own", 60, -4, -4, -4, -4, -4, -4, 30);
	check_whole();
	shut();
}

/* A column that begins above the bottom: how far its foot is from there, and how high it is */
struct span {
	int32_t foot, height;
};

static void check_spans_at(const char *name, const struct span *want, int line)
{
	lv_area_t a = place(name);

	for (int i = 0; i < TEST_HOURS; i++) {
		struct span now = { 0 };
		int32_t x = a.x1 + i * 15 + 5;

		for (int32_t y = a.y2; y >= a.y1; y--) {
			if (!is(x, y, RED))
				continue;
			if (!now.height)
				now.foot = a.y2 - y;
			now.height = a.y2 - y + 1 - now.foot;
		}
		if (now.foot != want[i].foot || now.height != want[i].height) {
			printf("  FAIL %s: column %d is %d from %d, not %d from %d, line %d\n",
			       name, i, (int)now.height, (int)now.foot, (int)want[i].height,
			       (int)want[i].foot, line);
			test_failures++;
		}
	}
}
#define check_spans(name, ...)                                         \
	do {                                                           \
		const struct span want_[TEST_HOURS] = { __VA_ARGS__ }; \
		check_spans_at(name, want_, __LINE__);                 \
	} while (0)

static void check_from(void)
{
	s_values = (struct test_shapes){
		.most = 100,
		.hours = { 60, 100, 50, 0, 100, 40, 4, 10 },
		.from = { 20, 0, 50, 30, 95, 60, 1, 0 },
	};
	publish();
	if (!open("S:test/xml/spans.xml"))
		return;
	run_for(20);
	/* One that would be lower than wide, as of a value alone, is a dot around its middle that
	 * stays within; one that begins above its value is such a dot, and one of 0 is not there */
	check_spans("span", { 20, 40 }, { 0, 100 }, { 44, 11 }, { 0, 0 }, { 89, 11 }, { 34, 11 },
		    { 0, 11 }, { 0, 11 });
	/* With corners of 2 px it may be lower, and a stub stands at the bottom */
	check_spans("stubs", { 20, 40 }, { 0, 100 }, { 47, 5 }, { 0, 0 }, { 95, 5 }, { 37, 5 },
		    { 0, 5 }, { 0, 10 });
	CHECK(is(place("stubs").x1 + 3 * 15 + 5, place("stubs").y2, BLUE));
	check_whole();

	/* Only the beginning is another one: lower, higher, and a column where none was */
	s_values.from[0] = 10;
	s_values.from[1] = 30;
	publish();
	run_for(SEEN_MS);
	check_spans("span", { 10, 50 }, { 30, 70 }, { 44, 11 }, { 0, 0 }, { 89, 11 }, { 34, 11 },
		    { 0, 11 }, { 0, 11 });
	check_whole();
	s_values.hours[3] = 80;
	s_values.hours[0] = 30;
	s_values.most = 200;
	publish();
	run_for(SEEN_MS);
	check_spans("span", { 4, 11 }, { 15, 35 }, { 19, 11 }, { 15, 25 }, { 43, 11 }, { 14, 11 },
		    { 0, 11 }, { 0, 11 });
	check_whole();
	/* Both gone */
	memset(s_values.hours, 0, sizeof(s_values.hours));
	publish();
	run_for(SEEN_MS);
	check_spans("span", { 0, 0 });
	check_whole();
	shut();
}

/* A page that is not in sight has its picture drawn again once a shape on it has changed, and only
 * then */
static void check_still(void)
{
	int rc = 0;

	s_values = (struct test_shapes){ .value = 40, .most = 100, .hours = { 10, 20, 30 } };
	publish();
	if (!open("S:test/xml/shapes.xml"))
		return;
	run_for(1100);
	lv_obj_set_hidden(s_page, true);
	for (int part = 0; part < 4; part++) {
		for (int i = 0; i < 40 && rc != 1; i++)
			rc = gui_still_step(s_page, 24);
		CHECK_EQ(rc, 1);
		if (part == 0)
			s_values.value = 41;
		else if (part == 1)
			s_values.hours[1] = 21;
		else if (part == 2)
			s_values.mark = 9;
		publish();
		gui_step();
		rc = gui_still_step(s_page, 1);
		CHECK_EQ(rc, part < 3 ? 0 : 1);
	}
	gui_still_pages(NULL, 0);
	shut();
}

void test_values_as_shapes(void)
{
	lv_display_t *display = lv_display_get_default();

	check_wrong();
	check_series();
	s_panel = lv_draw_buf_create(SIDE, SIDE, LV_COLOR_FORMAT_RGB565, 0);
	CHECK(s_panel != NULL);
	if (!s_panel)
		return;
	lv_display_add_event_cb(display, flushed, LV_EVENT_FLUSH_START, display);
	lv_obj_invalidate(lv_screen_active());
	run_for(10);
	check_values();
	check_ends();
	check_motion();
	check_halves();
	check_opening();
	check_drawn();
	check_last_px();
	check_bars();
	check_from();
	lv_display_remove_event_cb_with_user_data(display, flushed, display);
	lv_draw_buf_destroy(s_panel);
	s_panel = NULL;
	check_still();
}
