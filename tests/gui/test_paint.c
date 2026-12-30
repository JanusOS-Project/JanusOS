// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the focused state of a page's presentation attributes. focusedBackground,
 * focusedBorderColor and focusedTextColor, in a Style or on an element, paint LV_STATE_FOCUSED
 * alone: an object shows its normal colors until it is given the state and the focused ones
 * then, each object its own; the pressed and checked colors are mapped as before. The page is
 * sys/test/xml/focused.xml. And the look of a finger on what takes taps (pressed.xml): the
 * default one where nothing names another, and none on a page or its ground. And the system's
 * switch, whose colors a page may name.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/target.h"
#include "loader/loader.h"

#define FOCUSED "S:test/xml/focused.xml"
#define TAPS	"S:test/xml/pressed.xml"

static lv_color_t background(lv_obj_t *obj)
{
	return lv_obj_get_style_bg_color(obj, LV_PART_MAIN);
}

static lv_color_t border(lv_obj_t *obj)
{
	return lv_obj_get_style_border_color(obj, LV_PART_MAIN);
}

static lv_color_t text(lv_obj_t *obj)
{
	return lv_obj_get_style_text_color(obj, LV_PART_MAIN);
}

/* Whether obj paints these background, border and text colors */
static bool paints(lv_obj_t *obj, uint32_t bg, uint32_t edge, uint32_t ink)
{
	return lv_color_eq(background(obj), lv_color_hex(bg)) &&
	       lv_color_eq(border(obj), lv_color_hex(edge)) &&
	       lv_color_eq(text(obj), lv_color_hex(ink));
}

/* The colors of one object through the state: normal, then focused, then normal again */
static void through_focus(lv_obj_t *obj, uint32_t bg, uint32_t edge, uint32_t ink)
{
	CHECK(paints(obj, bg, edge, ink));
	lv_obj_add_state(obj, LV_STATE_FOCUSED);
	CHECK(paints(obj, 0x10281a, 0x30d158, 0xffffff));
	lv_obj_remove_state(obj, LV_STATE_FOCUSED);
	CHECK(paints(obj, bg, edge, ink));
}

void test_paint(void)
{
	lv_obj_t *scr = lv_screen_active();
	lv_obj_t *page, *styled, *local, *pressed, *checked;

	CHECK_EQ(test_component("t_focused", FOCUSED), 0);
	page = loader_create(scr, "t_focused");
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_focused");
		return;
	}
	styled = lv_obj_find_by_name(page, "styled");
	local = lv_obj_find_by_name(page, "local");
	pressed = lv_obj_find_by_name(page, "pressed");
	checked = lv_obj_find_by_name(page, "checked");
	CHECK(styled && local && pressed && checked);
	if (!styled || !local || !pressed || !checked)
		goto done;

	/* A Style's focused colors, and an element's own */
	through_focus(styled, 0x1c1c1e, 0x2c2c2e, 0xaaaaaa);
	through_focus(local, 0x2c2c2e, 0x3a3a3c, 0xbbbbbb);
	/* The state is one object's: another object's colors stay as they were */
	lv_obj_add_state(styled, LV_STATE_FOCUSED);
	CHECK(paints(local, 0x2c2c2e, 0x3a3a3c, 0xbbbbbb));
	CHECK(lv_color_eq(background(pressed), lv_color_hex(0x1c1c1e)));
	lv_obj_remove_state(styled, LV_STATE_FOCUSED);

	/* Pressed and checked keep their mappings */
	lv_obj_add_state(pressed, LV_STATE_PRESSED);
	CHECK(lv_color_eq(background(pressed), lv_color_hex(0xff3b30)));
	lv_obj_remove_state(pressed, LV_STATE_PRESSED);
	CHECK(lv_color_eq(background(pressed), lv_color_hex(0x1c1c1e)));
	lv_obj_add_state(checked, LV_STATE_CHECKED);
	CHECK(lv_color_eq(background(checked), lv_color_hex(0x0a84ff)));
	lv_obj_remove_state(checked, LV_STATE_CHECKED);
	CHECK(lv_color_eq(background(checked), lv_color_hex(0x1c1c1e)));

done:
	lv_obj_delete(page);
	loader_component_drop("t_focused");
	CHECK_EQ(lv_obj_get_child_count(scr), 0);
}

/* What LVGL is told to draw again */
static void told(lv_event_t *e)
{
	lv_area_t *all = lv_event_get_user_data(e);
	const lv_area_t *area = lv_event_get_param(e);

	if (all->x1 > all->x2)
		*all = *area;
	all->x1 = LV_MIN(all->x1, area->x1);
	all->y1 = LV_MIN(all->y1, area->y1);
	all->x2 = LV_MAX(all->x2, area->x2);
	all->y2 = LV_MAX(all->y2, area->y2);
}

/* A finger goes down on the element of that name and off it: how much darker it is, and that
 * nothing outside it is drawn again */
static lv_opa_t darker(lv_obj_t *page, const char *name)
{
	lv_display_t *display = lv_display_get_default();
	lv_obj_t *obj = lv_obj_find_by_name(page, name);
	lv_area_t all = { 1, 1, 0, 0 }, at;
	lv_opa_t opa;

	CHECK(obj != NULL);
	if (obj == NULL)
		return LV_OPA_TRANSP;
	lv_obj_get_coords(obj, &at);
	lv_display_add_event_cb(display, told, LV_EVENT_INVALIDATE_AREA, &all);
	lv_obj_send_event(obj, LV_EVENT_PRESSED, NULL);
	CHECK(lv_obj_has_state(obj, LV_STATE_PRESSED));
	opa = lv_obj_get_style_recolor_opa(obj, LV_PART_MAIN);
	lv_obj_send_event(obj, LV_EVENT_RELEASED, NULL);
	lv_obj_update_layout(page);
	lv_display_remove_event_cb_with_user_data(display, told, &all);
	CHECK_EQ(lv_obj_get_style_recolor_opa(obj, LV_PART_MAIN), LV_OPA_TRANSP);
	if (all.x1 <= all.x2 && opa == LV_OPA_40)
		CHECK(all.x1 >= at.x1 && all.y1 >= at.y1 && all.x2 <= at.x2 && all.y2 <= at.y2);
	return opa;
}

/* A switch's track, whole and round, and the knob on it, a white disc inside the track */
static void check_switch(lv_obj_t *page, const char *name, uint32_t off, uint32_t on)
{
	lv_obj_t *obj = lv_obj_find_by_name(page, name);

	CHECK(obj != NULL);
	if (obj == NULL)
		return;
	for (int round = 0; round < 3; round++) {
		lv_obj_set_checked(obj, round & 1);
		/* The renderer moves the knob, and the theme fades */
		for (int i = 0; i < 50; i++) {
			osal_sleep_ms(5);
			gui_step();
		}
		CHECK(lv_color_eq(background(obj), lv_color_hex(round & 1 ? on : off)));
		CHECK_EQ(lv_obj_get_style_bg_opa(obj, LV_PART_MAIN), LV_OPA_COVER);
		CHECK(lv_obj_get_style_radius(obj, LV_PART_MAIN) >= lv_obj_get_height(obj) / 2);
		/* Nothing drawn over the track but the knob */
		CHECK_EQ(lv_obj_get_style_bg_opa(obj, LV_PART_INDICATOR), LV_OPA_TRANSP);
		CHECK(lv_color_eq(lv_obj_get_style_bg_color(obj, LV_PART_KNOB), lv_color_white()));
		CHECK_EQ(lv_obj_get_style_bg_opa(obj, LV_PART_KNOB), LV_OPA_COVER);
		CHECK(lv_obj_get_style_pad_top(obj, LV_PART_KNOB) < 0);
	}
	lv_obj_set_checked(obj, false);
}

/* What takes taps is a target, and nothing else. What is in one leaves the tap to it, unless a
 * finger scrolls it */
static void check_targets(lv_obj_t *page)
{
	static const struct {
		const char *name;
		bool target, taken;
	} parts[] = {
		{ "ground", true, true },  { "bare", true, true },   { "box", true, true },
		{ "nav", true, true },	   { "switch", true, true }, { "button", true, true },
		{ "picker", true, true },  { "own", true, true },    { "text", false, false },
		{ "plain", false, false }, { "held", false, false }, { "moves", false, true },
	};

	CHECK(gui_target_is(page));
	for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
		const lv_obj_t *obj = lv_obj_find_by_name(page, parts[i].name);

		CHECK(obj != NULL);
		if (obj == NULL)
			continue;
		if (gui_target_is(obj) != parts[i].target ||
		    lv_obj_is_clickable(obj) != parts[i].taken)
			printf("  %s\n", parts[i].name);
		CHECK_EQ(gui_target_is(obj), parts[i].target);
		CHECK_EQ(lv_obj_is_clickable(obj), parts[i].taken);
	}
}

void test_press_look(void)
{
	lv_obj_t *scr = lv_screen_active(), *page;

	CHECK_EQ(test_component("t_pressed", TAPS), 0);
	page = loader_create(scr, "t_pressed");
	CHECK(page != NULL);
	if (page != NULL) {
		lv_obj_update_layout(page);
		check_targets(page);
		/* The default one, each time alike */
		CHECK_EQ(darker(page, "bare"), LV_OPA_40);
		CHECK_EQ(darker(page, "bare"), LV_OPA_40);
		CHECK_EQ(darker(page, "box"), LV_OPA_40);
		CHECK_EQ(darker(page, "nav"), LV_OPA_40);
		CHECK_EQ(darker(page, "switch"), LV_OPA_40);
		/* A color of its own, or a Style's, alone; and the theme's look of a button */
		CHECK_EQ(darker(page, "own"), LV_OPA_TRANSP);
		CHECK_EQ(darker(page, "styled"), LV_OPA_TRANSP);
		CHECK_EQ(darker(page, "when"), LV_OPA_TRANSP);
		CHECK(darker(page, "button") != LV_OPA_40);
		/* None: the page and its ground, a row without an action, and a Picker */
		CHECK_EQ(darker(page, "ground"), LV_OPA_TRANSP);
		lv_obj_send_event(page, LV_EVENT_PRESSED, NULL);
		CHECK_EQ(lv_obj_get_style_recolor_opa(page, LV_PART_MAIN), LV_OPA_TRANSP);
		lv_obj_send_event(page, LV_EVENT_RELEASED, NULL);
		CHECK_EQ(darker(page, "plain"), LV_OPA_TRANSP);
		CHECK_EQ(darker(page, "picker"), LV_OPA_TRANSP);
		/* The system's switch, and one with a page's own colors */
		check_switch(page, "switch", 0x39393d, 0x30d158);
		check_switch(page, "painted", 0x101010, 0x0a84ff);
		lv_obj_delete(page);
	}
	loader_component_drop("t_pressed");
	CHECK_EQ(lv_obj_get_child_count(scr), 0);
}
