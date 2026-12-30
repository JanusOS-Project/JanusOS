// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the scroll indicator (gui/loader/indicator.c), which every element that scrolls by
 * design has and no other. It shows as its page is first drawn, only with content past its element,
 * and again whenever the content moves, by a finger or by the crown; whole until the pause is over,
 * then faded out. A move redraws no more than the move itself, the fade its track alone. Its track
 * is one length at one place of the screen, whatever the page; its thumb says how much of the
 * content shows and where, and presses against an end that the content is past. Of several only the
 * one that moves shows. It goes with the screen, with content that comes to fit and with its page,
 * and no animation of it is left after any of them.
 */
#include "harness.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "gui/crown.h"
#include "gui/follow.h"
#include "gui/gui.h"
#include "loader/indicator.h"
#include "loader/loader.h"
#include "screen/pointer.h"
#include "src/stdlib/builtin/lv_tlsf.h"

#define PAGE  "S:test/xml/indicator.xml"
#define LONG  "S:test/xml/indicator_long.xml"
#define ROW   "S:test/xml/indicator_row.xml"
#define FITS  "S:test/xml/indicator_fits.xml"
#define MODES "S:test/xml/indicator_modes.xml"
#define TWO   "S:test/xml/indicator_two.xml"

/* As indicator.c has them: the track and the thumb in px, and its times in ms */
#define TRACK	  76
#define THICKNESS 6
#define EDGE	  10
#define SHORTEST  12
#define PRESSED	  6
#define OPEN_MS	  1200
#define MOVED_MS  900
#define FADE_MS	  250
/* How much later than its time the indicator may still show, or change, by LVGL's timers */
#define SLACK_MS 100

static struct gui_pointer *s_pointer;
static lv_indev_t *s_indev;
/* The animations LVGL has running while no indicator shows */
static uint32_t s_rest;
/* When the content last moved, by the LV_EVENT_SCROLL the test's own callback sees */
static uint32_t s_moved;
/* The areas invalidated while recording, and how many there were; whether LVGL draws, when
 * what it sends as LV_EVENT_INVALIDATE_AREA asks the size of a part of the buffer instead */
static struct {
	lv_area_t area[256];
	unsigned count;
	bool on;
	bool rendering;
} s_damage;

static void moved(lv_event_t *e)
{
	(void)e;
	s_moved = lv_tick_get();
}

static void invalidated(lv_event_t *e)
{
	const lv_area_t *a = lv_event_get_param(e);

	if (!s_damage.on || s_damage.rendering)
		return;
	if (s_damage.count < DC_ARRAY_SIZE(s_damage.area))
		s_damage.area[s_damage.count] = *a;
	s_damage.count++;
}

static void rendering(lv_event_t *e)
{
	s_damage.rendering = lv_event_get_code(e) == LV_EVENT_RENDER_START;
}

static void record(bool on)
{
	if (on)
		s_damage.count = 0;
	s_damage.on = on;
}

/* Whether a is all within b */
static bool inside(const lv_area_t *a, const lv_area_t *b)
{
	return a->x1 >= b->x1 && a->y1 >= b->y1 && a->x2 <= b->x2 && a->y2 <= b->y2;
}

/* Every area recorded within bounds, and none lost for want of room */
static bool damage_within(const lv_area_t *bounds)
{
	if (s_damage.count > DC_ARRAY_SIZE(s_damage.area))
		return false;
	for (unsigned i = 0; i < s_damage.count; i++)
		if (!inside(&s_damage.area[i], bounds)) {
			printf("  damage %d,%d..%d,%d out of %d,%d..%d,%d\n",
			       (int)s_damage.area[i].x1, (int)s_damage.area[i].y1,
			       (int)s_damage.area[i].x2, (int)s_damage.area[i].y2, (int)bounds->x1,
			       (int)bounds->y1, (int)bounds->x2, (int)bounds->y2);
			return false;
		}
	return true;
}

/* The gui's turns, every 5 ms, until ms have passed on LVGL's clock since start */
static void until(uint32_t start, uint32_t ms)
{
	while (lv_tick_elaps(start) < ms) {
		osal_sleep_ms(5);
		gui_step();
	}
}

/* The gui's turns until a frame is drawn, and one of LVGL's animation steps after it; returns
 * when the frame was drawn */
static uint32_t frame(void)
{
	unsigned frames = frames_drawn();
	uint32_t start = lv_tick_get(), drawn;

	while (frames_drawn() == frames && lv_tick_elaps(start) < 500) {
		osal_sleep_ms(5);
		gui_step();
	}
	CHECK(frames_drawn() != frames);
	drawn = lv_tick_get();
	until(drawn, 50);
	return drawn;
}

/* The gui's turns until the content has not moved for ms */
static void still_for(uint32_t ms)
{
	while (lv_tick_elaps(s_moved) < ms) {
		osal_sleep_ms(5);
		gui_step();
	}
}

/* The indicator of an object now, its layout up to date */
static struct indicator_view look(lv_obj_t *obj)
{
	struct indicator_view view;

	lv_obj_update_layout(obj);
	(void)indicator_look(obj, &view);
	return view;
}

static bool shown(lv_obj_t *obj)
{
	return look(obj).level != LV_OPA_TRANSP;
}

static bool whole(lv_obj_t *obj)
{
	return look(obj).level == LV_OPA_COVER;
}

/* Where the track of a list as wide as the screen is: beside the crown, whatever the list */
static lv_area_t track(void)
{
	lv_display_t *d = lv_display_get_default();
	int32_t w = lv_display_get_horizontal_resolution(d);
	int32_t middle = lv_display_get_vertical_resolution(d) / 3;

	return (lv_area_t){ w - 1 - EDGE - THICKNESS + 1, middle - TRACK / 2, w - 1 - EDGE,
			    middle - TRACK / 2 + TRACK - 1 };
}

static bool same(const lv_area_t *a, const lv_area_t *b)
{
	return inside(a, b) && inside(b, a);
}

/* The thumb for so many px that show of so many, the content so far in */
static void check_thumb(lv_obj_t *obj, int32_t shows, int32_t all, int32_t in)
{
	struct indicator_view v = look(obj);
	int32_t length = LV_MAX(TRACK * shows / all, SHORTEST);

	CHECK_EQ(lv_area_get_height(&v.track), TRACK);
	CHECK_EQ(lv_area_get_width(&v.track), THICKNESS);
	CHECK_EQ(lv_area_get_height(&v.thumb), length);
	CHECK_EQ(v.thumb.x1, v.track.x1);
	CHECK_EQ(v.thumb.x2, v.track.x2);
	CHECK_EQ(v.thumb.y1, v.track.y1 + (TRACK - length) * in / (all - shows));
}

/* How far the content goes, once laid out */
static int32_t scroll_limit(lv_obj_t *obj)
{
	lv_obj_update_layout(obj);
	return lv_obj_get_scroll_top(obj) + lv_obj_get_scroll_bottom(obj);
}

static void center(lv_obj_t *obj, int32_t *x, int32_t *y)
{
	lv_area_t place;

	lv_obj_update_layout(obj);
	lv_obj_get_coords(obj, &place);
	*x = (place.x1 + place.x2) / 2;
	*y = (place.y1 + place.y2) / 2;
}

static void point(int32_t x, int32_t y, bool pressed)
{
	gui_pointer_report(s_pointer, x, y, pressed);
	lv_indev_read(s_indev);
}

/* A finger that goes down on obj, moves by (dx, dy) in ten steps of 10 ms and lifts */
static void drag(lv_obj_t *obj, int32_t dx, int32_t dy)
{
	int32_t x, y;

	center(obj, &x, &y);
	point(x, y, true);
	for (int i = 1; i <= 10; i++) {
		osal_sleep_ms(10);
		point(x + dx * i / 10, y + dy * i / 10, true);
	}
	point(x + dx, y + dy, false);
}

static lv_obj_t *build(const char *name, const char *path)
{
	CHECK_EQ(test_component(name, path), 0);
	return loader_create(lv_screen_active(), name);
}

static void drop(lv_obj_t *page, const char *name)
{
	lv_obj_delete(page);
	loader_component_drop(name);
}

/* The Scroll of a page, and the test's eye on its moves; NULL drops the page */
static lv_obj_t *scroll_of(lv_obj_t **page, const char *name, const char *id)
{
	lv_obj_t *obj = *page ? lv_obj_find_by_name(*page, id) : NULL;

	CHECK(obj != NULL);
	if (!obj) {
		if (*page)
			lv_obj_delete(*page);
		*page = NULL;
		loader_component_drop(name);
		return NULL;
	}
	lv_obj_add_event_cb(obj, moved, LV_EVENT_SCROLL, NULL);
	return obj;
}

/* Built, then first drawn: shown for OPEN_MS, whole, then faded out within FADE_MS, the thumb at
 * the start of its track; at its end once the content has moved there. Content that fits shows
 * nothing, and runs nothing. */
static void check_open(void)
{
	lv_obj_t *page = build("t_indicator", PAGE);
	lv_obj_t *list = scroll_of(&page, "t_indicator", "list");
	struct indicator_view v;
	lv_area_t place = track();
	uint32_t drawn;

	if (!list)
		return;
	s_rest = lv_anim_count_running();
	/* Built, not drawn: nothing yet, and LVGL's own bar never */
	CHECK_EQ(lv_obj_get_scrollbar_mode(list), LV_SCROLLBAR_MODE_OFF);
	CHECK(!shown(list));
	CHECK_EQ(lv_anim_count_running(), s_rest);
	drawn = frame();
	CHECK(whole(list));
	CHECK_EQ(lv_anim_count_running(), s_rest + 1);
	v = look(list);
	CHECK(same(&v.track, &place));
	CHECK_EQ(lv_obj_get_height(list), 200);
	check_thumb(list, 200, 200 + scroll_limit(list), 0);
	until(drawn, OPEN_MS - SLACK_MS);
	CHECK(whole(list));
	until(drawn, OPEN_MS + FADE_MS + SLACK_MS);
	CHECK(!shown(list));
	CHECK_EQ(lv_anim_count_running(), s_rest);

	/* A programmatic scroll moves the content too */
	lv_obj_scroll_to_y(list, 100, LV_ANIM_OFF);
	CHECK(whole(list));
	check_thumb(list, 200, 200 + scroll_limit(list), 100);
	lv_obj_scroll_to_y(list, LV_COORD_MAX, LV_ANIM_OFF);
	v = look(list);
	CHECK_EQ(v.thumb.y2, place.y2);
	still_for(MOVED_MS + FADE_MS + SLACK_MS);
	CHECK(!shown(list));
	CHECK_EQ(lv_anim_count_running(), s_rest);
	drop(page, "t_indicator");

	page = build("t_indicator_fits", FITS);
	list = scroll_of(&page, "t_indicator_fits", "list");
	if (!list)
		return;
	frame();
	CHECK(!indicator_look(list, &v));
	CHECK(!shown(list));
	CHECK_EQ(lv_anim_count_running(), s_rest);
	/* Nor as the crown pulls it out and it comes back */
	CHECK(gui_crown_turn(page, 1, 4));
	until(lv_tick_get(), 60);
	CHECK(lv_obj_get_scroll_top(list) > 0);
	CHECK(!shown(list));
	drop(page, "t_indicator_fits");
}

/* What an end does to the thumb: it stays there and gets shorter with the way past it, down to
 * PRESSED, and is as it was once the content is back */
static void check_pressed(void)
{
	lv_obj_t *page = build("t_indicator", PAGE);
	lv_obj_t *list = scroll_of(&page, "t_indicator", "list");
	lv_area_t place = track();

	if (!list)
		return;
	frame();
	for (int end = 0; end < 2; end++) {
		int32_t last = INT32_MAX, rest, at;
		struct indicator_view v;

		lv_obj_scroll_to_y(list, end ? LV_COORD_MAX : 0, LV_ANIM_OFF);
		v = look(list);
		rest = lv_area_get_height(&v.thumb);
		at = lv_obj_get_scroll_y(list);
		/* 66 px is as far as 200 px give (SCROLLER_STRETCH) */
		for (int32_t past = 1; past <= 100; past++) {
			int32_t length;

			lv_obj_scroll_by(list, 0, end ? -1 : 1, LV_ANIM_OFF);
			CHECK_EQ(lv_obj_get_scroll_y(list), at + (end ? past : -past));
			v = look(list);
			length = lv_area_get_height(&v.thumb);
			CHECK(same(&v.track, &place));
			CHECK_EQ(end ? v.thumb.y2 : v.thumb.y1, end ? place.y2 : place.y1);
			CHECK(length <= last && length >= PRESSED);
			if (past == 33)
				CHECK(LV_ABS(length - (rest + PRESSED) / 2) <= 1);
			if (past > 66)
				CHECK_EQ(length, PRESSED);
			last = length;
		}
		lv_obj_scroll_to_y(list, at, LV_ANIM_OFF);
		v = look(list);
		CHECK_EQ(lv_area_get_height(&v.thumb), rest);
	}
	drop(page, "t_indicator");
}

/* A finger's drag and a turn of the crown each show it, whole until MOVED_MS after the content
 * last moved, and gone FADE_MS after that */
static void check_moves(void)
{
	lv_obj_t *page = build("t_indicator", PAGE);
	lv_obj_t *list = scroll_of(&page, "t_indicator", "list");
	uint32_t drawn;

	if (!list)
		return;
	drawn = frame();
	until(drawn, OPEN_MS + FADE_MS + SLACK_MS);
	CHECK(!shown(list));

	drag(list, 0, -60);
	CHECK(whole(list));
	CHECK(lv_obj_get_scroll_top(list) > 0);
	still_for(MOVED_MS - SLACK_MS);
	CHECK(whole(list));
	still_for(MOVED_MS + FADE_MS + SLACK_MS);
	CHECK(!shown(list));
	CHECK_EQ(lv_anim_count_running(), s_rest);

	/* A detent, as the port sends it: shown as the crown's animation moves the content */
	CHECK(gui_crown_turn(page, 1, 4));
	until(lv_tick_get(), 40);
	CHECK(whole(list));
	still_for(MOVED_MS - SLACK_MS);
	CHECK(whole(list));
	still_for(MOVED_MS + FADE_MS + SLACK_MS);
	CHECK(!shown(list));
	CHECK_EQ(lv_anim_count_running(), s_rest);
	drop(page, "t_indicator");
}

/* What is drawn again: while the crown moves the content, the Scroll, which the move redraws
 * anyway, and nothing else; while the indicator stays whole, nothing; as it fades, its track
 * alone */
static void check_damage(void)
{
	lv_obj_t *page = build("t_indicator", PAGE);
	lv_obj_t *list = scroll_of(&page, "t_indicator", "list");
	lv_area_t c, s = track();
	uint32_t drawn;

	if (!list)
		return;
	drawn = frame();
	until(drawn, OPEN_MS + FADE_MS + SLACK_MS);
	/* What LVGL invalidates for the Scroll as a whole, as each step of a scroll does: its
	 * area, which nothing of it draws beyond */
	lv_obj_get_coords(list, &c);

	record(true);
	CHECK(gui_crown_turn(page, 1, 4));
	/* Until the content rests */
	until(lv_tick_get(), 40);
	still_for(150);
	record(false);
	CHECK(s_damage.count > 0);
	CHECK(damage_within(&c));
	CHECK(whole(list));

	/* Whole: no step of its animation draws anything, once the picture that the list has moved
	 * on has gone (gui/scroll.h) */
	still_for(GUI_FOLLOW_OVER_MS + 200);
	CHECK(whole(list));
	record(true);
	still_for(MOVED_MS - SLACK_MS);
	record(false);
	CHECK_EQ(s_damage.count, 0);

	/* The fade: the track, at each step */
	record(true);
	still_for(MOVED_MS + FADE_MS + SLACK_MS);
	record(false);
	CHECK(!shown(list));
	CHECK(s_damage.count > 1);
	CHECK(damage_within(&s));
	drop(page, "t_indicator");
}

/* Content a hundred times as long as its Scroll: a thumb of SHORTEST px on the same track. While it
 * shows, content that changes, as text in another language does, gives it its length again; content
 * that comes to fit hides it at the next step, and ends its animation. */
static void check_length(void)
{
	lv_obj_t *page = build("t_indicator_long", LONG);
	lv_obj_t *list = scroll_of(&page, "t_indicator_long", "long");
	lv_area_t place = track();
	struct indicator_view v;

	if (!list)
		return;
	frame();
	CHECK(whole(list));
	v = look(list);
	CHECK(same(&v.track, &place));
	check_thumb(list, 200, 200 + scroll_limit(list), 0);
	CHECK_EQ(lv_area_get_height(&v.thumb), SHORTEST);
	lv_obj_scroll_to_y(list, LV_COORD_MAX, LV_ANIM_OFF);
	v = look(list);
	CHECK_EQ(v.thumb.y2, place.y2);
	CHECK_EQ(lv_area_get_height(&v.thumb), SHORTEST);

	/* Back at the start, where content that changes moves nothing: of shorter content more
	 * shows, and the track alone is drawn again for that */
	lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
	for (uint32_t i = 0; i < lv_obj_get_child_count(list); i++)
		lv_obj_set_height(lv_obj_get_child(list, (int32_t)i), 100);
	lv_obj_update_layout(list);
	until(lv_tick_get(), 50);
	CHECK(whole(list));
	check_thumb(list, 200, 200 + scroll_limit(list), 0);
	v = look(list);
	CHECK(lv_area_get_height(&v.thumb) > SHORTEST);

	/* Content that fits: gone at the next step, with its animation */
	for (uint32_t i = 0; i < lv_obj_get_child_count(list); i++)
		lv_obj_set_height(lv_obj_get_child(list, (int32_t)i), 10);
	lv_obj_update_layout(list);
	until(lv_tick_get(), 50);
	CHECK(!shown(list));
	CHECK_EQ(lv_anim_count_running(), s_rest);
	drop(page, "t_indicator_long");
}

/* A row's indicator, across: along the bottom of its element, 10 px from it, in the middle */
static void check_row(void)
{
	lv_obj_t *page = build("t_indicator_row", ROW);
	lv_obj_t *row = scroll_of(&page, "t_indicator_row", "row");
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	struct indicator_view v;
	lv_area_t c;
	uint32_t drawn;

	if (!row)
		return;
	drawn = frame();
	CHECK(whole(row));
	lv_obj_get_coords(row, &c);
	v = look(row);
	CHECK_EQ(v.track.y2, c.y2 - EDGE);
	CHECK_EQ(lv_area_get_height(&v.track), THICKNESS);
	CHECK_EQ(lv_area_get_width(&v.track), TRACK);
	CHECK_EQ(v.track.x1, w / 2 - TRACK / 2);
	CHECK_EQ(v.thumb.x1, v.track.x1);
	until(drawn, OPEN_MS + FADE_MS + SLACK_MS);
	CHECK(!shown(row));
	drag(row, -60, 0);
	CHECK(whole(row));
	lv_obj_scroll_to_x(row, LV_COORD_MAX, LV_ANIM_OFF);
	v = look(row);
	CHECK_EQ(v.thumb.x2, v.track.x2);
	drop(page, "t_indicator_row");
	/* Once what the finger's release set going is over */
	until(lv_tick_get(), 600);
	CHECK_EQ(lv_anim_count_running(), s_rest);
}

/* Two that scroll: as the page opens the outer one shows, then the one that moves, and no other */
static void check_two(void)
{
	lv_obj_t *page = build("t_indicator_two", TWO);
	lv_obj_t *row = scroll_of(&page, "t_indicator_two", "row");

	if (!row)
		return;
	frame();
	CHECK(whole(page) && !shown(row));
	CHECK_EQ(lv_anim_count_running(), s_rest + 1);
	lv_obj_scroll_to_x(row, 40, LV_ANIM_OFF);
	CHECK(whole(row) && !shown(page));
	until(lv_tick_get(), 40);
	CHECK(whole(row) && !shown(page));
	lv_obj_scroll_to_y(page, 40, LV_ANIM_OFF);
	CHECK(whole(page) && !shown(row));
	CHECK_EQ(lv_anim_count_running(), s_rest + 1);
	/* The one that shows goes, and what is left of the page can show again */
	lv_obj_scroll_to_x(row, 80, LV_ANIM_OFF);
	lv_obj_delete(row);
	CHECK_EQ(lv_anim_count_running(), s_rest);
	lv_obj_scroll_to_y(page, 60, LV_ANIM_OFF);
	CHECK(whole(page));
	drop(page, "t_indicator_two");
	CHECK_EQ(lv_anim_count_running(), s_rest);
}

static void screen(enum dc_screen_state state)
{
	const struct dc_system_screen sc = { .state = state };

	CHECK_EQ(dc_publish(&dc_system_screen, &sc, sizeof(sc)), DC_OK);
	until(lv_tick_get(), 20);
}

/* The screen off while it shows: gone at once, nothing left to run, and nothing shown while the
 * crown's turn goes on moving the content; back on, it shows only once the content moves again.
 * The screen is left as it was, or on. */
static void check_screen(void)
{
	struct dc_system_screen was = { .state = DC_SCREEN_ON };
	lv_obj_t *page = build("t_indicator", PAGE);
	lv_obj_t *list = scroll_of(&page, "t_indicator", "list");

	if (!list)
		return;
	(void)dc_read(&dc_system_screen, &was, sizeof(was));
	frame();
	CHECK(whole(list));
	screen(DC_SCREEN_OFF);
	CHECK(!shown(list));
	CHECK_EQ(lv_anim_count_running(), s_rest);
	screen(DC_SCREEN_ON);
	CHECK(!shown(list));
	CHECK(gui_crown_turn(page, 1, 4));
	until(lv_tick_get(), 40);
	CHECK(whole(list));
	screen(DC_SCREEN_OFF);
	CHECK(!shown(list));
	s_moved = 0;
	until(lv_tick_get(), 600);
	CHECK(s_moved != 0);
	CHECK(!shown(list));
	CHECK_EQ(lv_anim_count_running(), s_rest);
	screen(DC_SCREEN_ON);
	CHECK(!shown(list));
	screen((enum dc_screen_state)was.state);
	drop(page, "t_indicator");
}

static lv_mem_monitor_t memory(void)
{
	lv_mem_monitor_t m;

	lv_mem_monitor(&m);
	return m;
}

/* The page goes while the indicator shows, after a turn, before it is ever drawn: nothing of it
 * is left, twenty times over */
static void check_lifetime(void)
{
	lv_obj_t *page = build("t_indicator", PAGE);
	lv_mem_monitor_t before, after;
	size_t split = lv_tlsf_block_size_min() + lv_tlsf_alloc_overhead();

	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_indicator");
		return;
	}
	frame();
	CHECK_EQ(lv_anim_count_running(), s_rest + 1);
	drop(page, "t_indicator");
	CHECK_EQ(lv_anim_count_running(), s_rest);

	before = memory();
	for (unsigned i = 0; i < 20; i++) {
		page = build("t_indicator", PAGE);
		if (!page)
			break;
		if (i % 2) {
			frame();
			CHECK(gui_crown_turn(page, 1, 4));
			until(lv_tick_get(), 40);
		}
		drop(page, "t_indicator");
	}
	until(lv_tick_get(), CROWN_SCROLL_MS + SLACK_MS);
	after = memory();
	CHECK_EQ(after.used_cnt, before.used_cnt);
	CHECK(before.free_size < after.free_size + split);
	CHECK_EQ(lv_anim_count_running(), s_rest);
}

/* What has one: a List, a Scroll, and what says it scrolls; not what LVGL lets scroll as it does
 * every object, nor what says off, nor what no finger moves. LVGL's own bar shows on none */
static void check_modes(void)
{
	static const struct {
		const char *id;
		bool has;
	} elements[] = {
		{ "list", true },	{ "scroll", true }, { "says", true },
		{ "overflows", false }, { "off", false },   { "still", false },
	};
	lv_obj_t *page = build("t_indicator_modes", MODES);

	CHECK(page != NULL);
	if (page)
		frame();
	for (size_t i = 0; page && i < DC_ARRAY_SIZE(elements); i++) {
		lv_obj_t *obj = lv_obj_find_by_name(page, elements[i].id);
		struct indicator_view v;
		lv_area_t hor, ver;

		CHECK(obj != NULL);
		if (!obj)
			continue;
		CHECK_EQ(indicator_look(obj, &v), elements[i].has);
		lv_obj_scroll_to_y(obj, 20, LV_ANIM_OFF);
		CHECK_EQ(lv_obj_get_scroll_y(obj), 20);
		CHECK_EQ(shown(obj), elements[i].has);
		lv_obj_get_scrollbar_area(obj, &hor, &ver);
		CHECK(!lv_area_get_size(&hor) && !lv_area_get_size(&ver));
		/* One shorter than the track: within the element */
		if (elements[i].has) {
			lv_area_t c;

			lv_obj_get_coords(obj, &c);
			CHECK(inside(&v.track, &c) && inside(&v.thumb, &v.track));
			CHECK_EQ(lv_area_get_height(&v.track), lv_area_get_height(&c));
		}
	}
	if (page)
		drop(page, "t_indicator_modes");
	else
		loader_component_drop("t_indicator_modes");
	CHECK_EQ(lv_anim_count_running(), s_rest);
}

void test_indicator(void)
{
	lv_display_t *disp = lv_display_get_default();

	s_pointer = gui_pointer_create(disp);
	CHECK(s_pointer != NULL);
	if (!s_pointer)
		return;
	s_indev = gui_pointer_indev(s_pointer);
	CHECK(lv_display_add_event_cb(disp, invalidated, LV_EVENT_INVALIDATE_AREA, NULL) != NULL);
	CHECK(lv_display_add_event_cb(disp, rendering, LV_EVENT_RENDER_START, NULL) != NULL);
	CHECK(lv_display_add_event_cb(disp, rendering, LV_EVENT_RENDER_READY, NULL) != NULL);
	s_rest = lv_anim_count_running();

	check_open();
	check_pressed();
	check_moves();
	check_damage();
	check_length();
	check_row();
	check_two();
	check_screen();
	check_lifetime();
	check_modes();
	lv_display_remove_event_cb_with_user_data(disp, invalidated, NULL);
	lv_display_remove_event_cb_with_user_data(disp, rendering, NULL);
}
