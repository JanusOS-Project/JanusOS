// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: an element that is smaller under a finger (loader/press.h): it is so in its drawing
 * alone, gets there at once and springs back past its size, leaves nothing behind, and one that
 * cannot at a bearable price is darker instead.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/still.h"
#include "loader/loader.h"

#include <string.h>

#define PAGE   "t_press"
#define PATH   "S:test/xml/press_size.xml"
#define MARGIN 6

static lv_obj_t *s_page;
static lv_area_t s_told;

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

static lv_obj_t *part(const char *name)
{
	lv_obj_t *obj = lv_obj_find_by_name(s_page, name);

	CHECK(obj != NULL);
	return obj;
}

/* How much wider it is drawn than it is, in px, by its box or by the scale of all of it */
static int32_t wider(const lv_obj_t *obj)
{
	return 2 * lv_obj_get_style_transform_width(obj, LV_PART_MAIN) +
	       (lv_obj_get_style_transform_scale_x(obj, LV_PART_MAIN) - LV_SCALE_NONE) *
		       lv_obj_get_width(obj) / LV_SCALE_NONE;
}

static bool darker(lv_obj_t *obj)
{
	return lv_obj_get_style_recolor_opa(obj, LV_PART_MAIN) == LV_OPA_40;
}

static bool same(const lv_area_t *a, const lv_area_t *b)
{
	return !memcmp(a, b, sizeof(*a));
}

/* The least and the most it was wider by, and how long it moved */
struct went {
	int32_t least, most;
	uint32_t ms;
};

static struct went watch(const lv_obj_t *obj, uint32_t ms)
{
	uint32_t from = osal_time_ms();
	struct went w = { .least = wider(obj), .most = wider(obj) };
	int32_t was = wider(obj), now;

	while (osal_time_ms() - from < ms) {
		osal_sleep_ms(4);
		gui_step();
		now = wider(obj);
		w.least = LV_MIN(w.least, now);
		w.most = LV_MAX(w.most, now);
		if (now != was)
			w.ms = osal_time_ms() - from;
		was = now;
	}
	return w;
}

static void press(lv_obj_t *obj, bool down)
{
	lv_obj_send_event(obj, down ? LV_EVENT_PRESSED : LV_EVENT_RELEASED, NULL);
}

/* 20 percent smaller, soon, and back by a spring; the layout and what is inside do not hear of it,
 * and nothing around it is drawn again */
static void check_size(const char *name)
{
	lv_display_t *display = lv_display_get_default();
	lv_obj_t *obj = part(name), *child;
	lv_area_t at, after, inside = { 0 };
	int32_t less;
	struct went w;

	if (!obj)
		return;
	child = lv_obj_get_child(obj, 0);
	lv_obj_get_coords(obj, &at);
	if (child)
		lv_obj_get_coords(child, &inside);
	less = lv_obj_get_width(obj) / 5;
	s_told = (lv_area_t){ 1, 1, 0, 0 };
	lv_display_add_event_cb(display, told, LV_EVENT_INVALIDATE_AREA, NULL);
	press(obj, true);
	w = watch(obj, 40);
	CHECK(w.least < -2);
	w = watch(obj, 260);
	CHECK(wider(obj) >= -less && wider(obj) <= -less + 1);
	CHECK(w.least >= -less);
	CHECK(w.ms < 200);
	CHECK(!gui_motion_busy());
	CHECK(!darker(obj));
	lv_obj_update_layout(s_page);
	lv_obj_get_coords(obj, &after);
	CHECK(same(&at, &after));
	if (child) {
		lv_obj_get_coords(child, &after);
		CHECK(same(&inside, &after));
	}
	press(obj, false);
	w = watch(obj, 900);
	CHECK(w.most > 0 && w.most <= less / 4);
	CHECK(w.ms > 200 && w.ms < 700);
	CHECK_EQ(wider(obj), 0);
	CHECK(!gui_motion_busy());
	lv_display_remove_event_cb_with_user_data(display, told, NULL);
	/* Its own box, and the few px that the spring goes past it and a scaled picture needs */
	CHECK(s_told.x1 >= at.x1 - MARGIN && s_told.x2 <= at.x2 + MARGIN);
	CHECK(s_told.y1 >= at.y1 - MARGIN && s_told.y2 <= at.y2 + MARGIN);
	/* Nothing is left of it that LVGL would draw in another way for */
	CHECK_EQ(lv_obj_get_style_transform_scale_x(obj, LV_PART_MAIN), LV_SCALE_NONE);
	CHECK(!lv_obj_has_style_prop(obj, LV_PART_MAIN, LV_STYLE_TRANSFORM_WIDTH) ||
	      lv_obj_get_style_transform_width(obj, LV_PART_MAIN) == 0);
}

/* A tap is over before the size is reached: it turns round where it is, at its speed */
static void check_tap(void)
{
	lv_obj_t *obj = part("box");
	struct went w;

	if (!obj)
		return;
	for (int i = 0; i < 3; i++) {
		press(obj, true);
		w = watch(obj, 48);
		press(obj, false);
		CHECK(w.least < 0 && w.least >= (i ? -20 : -19));
		(void)watch(obj, 60);
	}
	(void)watch(obj, 900);
	CHECK_EQ(wider(obj), 0);
	CHECK(!gui_motion_busy());
}

/* What cannot be drawn smaller is darker, what is a page is neither */
static void check_other(void)
{
	lv_obj_t *obj = part("large"), *bare = part("bare"), *ground = part("ground");
	lv_obj_t *colored = part("colored");
	static void *all[256];
	unsigned n = 0;

	if (!obj || !bare || !ground || !colored)
		return;
	press(obj, true);
	(void)watch(obj, 60);
	CHECK(darker(obj));
	CHECK_EQ(wider(obj), 0);
	press(obj, false);
	CHECK(!darker(obj));
	press(ground, true);
	(void)watch(ground, 60);
	CHECK(!darker(ground));
	CHECK_EQ(wider(ground), 0);
	press(ground, false);
	/* A color of its own for a finger goes with the size */
	press(colored, true);
	(void)watch(colored, 200);
	CHECK(lv_color_eq(lv_obj_get_style_bg_color(colored, LV_PART_MAIN),
			  lv_color_hex(0x505050)));
	CHECK_EQ(wider(colored), -4);
	press(colored, false);
	(void)watch(colored, 700);
	/* A symbol needs a picture. Without room for that it is darker, and LVGL waits for none */
	for (n = 0; n < 256; n++) {
		all[n] = lv_malloc(4096);
		if (!all[n])
			break;
	}
	CHECK(n > 0 && n < 256);
	press(bare, true);
	(void)watch(bare, 60);
	CHECK(darker(bare));
	CHECK_EQ(wider(bare), 0);
	press(bare, false);
	(void)watch(bare, 20);
	while (n)
		lv_free(all[--n]);
}

/* The size changes nothing in the dark but in the end, and a page that is not in sight has its
 * picture drawn again */
static void check_unseen(void)
{
	lv_obj_t *obj = part("box");
	int rc = 0;

	if (!obj)
		return;
	press(obj, true);
	(void)watch(obj, 200);
	gui_set_dark(true);
	press(obj, false);
	gui_set_dark(false);
	(void)watch(obj, 900);
	CHECK_EQ(wider(obj), 0);
	gui_set_dark(true);
	press(obj, true);
	CHECK_EQ(wider(obj), -20);
	CHECK(!gui_motion_busy());
	press(obj, false);
	CHECK_EQ(wider(obj), 0);
	gui_set_dark(false);

	press(obj, true);
	(void)watch(obj, 200);
	lv_obj_set_hidden(s_page, true);
	for (int i = 0; i < 40 && rc != 1; i++)
		rc = gui_still_step(s_page, 24);
	CHECK_EQ(rc, 1);
	press(obj, false);
	(void)watch(obj, 40);
	CHECK_EQ(wider(obj), 0);
	CHECK(!gui_motion_busy());
	CHECK_EQ(gui_still_step(s_page, 1), 0);
	gui_still_pages(NULL, 0);
	lv_obj_set_hidden(s_page, false);
	gui_step();
}

void test_press_size(void)
{
	CHECK_EQ(test_component(PAGE, PATH), 0);
	s_page = loader_create(lv_screen_active(), PAGE);
	CHECK(s_page != NULL);
	if (s_page) {
		lv_obj_update_layout(s_page);
		gui_step();
		check_size("box");
		check_size("bare");
		check_size("button");
		check_tap();
		check_unseen();
		check_other();
		/* Deleted in the middle of its way */
		press(part("box"), true);
		(void)watch(part("box"), 40);
		CHECK(gui_motion_busy());
		lv_obj_delete(s_page);
		CHECK(!gui_motion_busy());
	}
	loader_component_drop(PAGE);
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 0);
}
