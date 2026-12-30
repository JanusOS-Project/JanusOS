// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: a list that scrolls on a picture (gui/scroll.h). Beside it, on a screen that is not
 * shown, a list with the same content that LVGL draws: what the two show is the same to the pixel
 * after each step, whatever changes meanwhile, and of the first only the rows that come into sight
 * are drawn.
 */
#include "harness.h"

#include "gui/compositor.h"
#include "gui/gesture.h"
#include "gui/gui.h"
#include "gui/scroll.h"
#include "osal/osal.h"

#include "lvgl.h"

#include <stdio.h>
#include <string.h>

#define ROWS  12
#define ROW_H 40
#define GAP   10
/* Within the rows of the draw buffer, whose size LVGL asks the display about before it draws */
#define LIST_Y	10
#define LIST_H	150
#define REST_MS 400

/* How often a row of the list on a picture has been drawn */
static unsigned drawn;

struct page {
	lv_obj_t *page, *list, *rows[ROWS], *labels[ROWS];
};

static void count(lv_event_t *e)
{
	(void)e;
	drawn++;
}

static struct page make(lv_obj_t *screen, bool counted)
{
	struct page p;

	p.page = lv_obj_create(screen);
	lv_obj_remove_style_all(p.page);
	lv_obj_set_size(p.page, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(p.page, lv_color_hex(0x102030), 0);
	lv_obj_set_style_bg_opa(p.page, LV_OPA_COVER, 0);
	p.list = lv_obj_create(p.page);
	lv_obj_remove_style_all(p.list);
	lv_obj_set_size(p.list, LV_PCT(100), LIST_H);
	lv_obj_set_y(p.list, LIST_Y);
	lv_obj_set_style_pad_hor(p.list, 12, 0);
	lv_obj_set_style_pad_top(p.list, 7, 0);
	lv_obj_set_flex_flow(p.list, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(p.list, GAP, 0);
	lv_obj_set_scrollbar_mode(p.list, LV_SCROLLBAR_MODE_ON);
	for (int i = 0; i < ROWS; i++) {
		lv_obj_t *row = lv_obj_create(p.list);

		lv_obj_remove_style_all(row);
		lv_obj_set_size(row, LV_PCT(100), ROW_H);
		lv_obj_set_style_radius(row, 12, 0);
		lv_obj_set_style_bg_color(row, lv_color_hex(0x203010 * (i % 5 + 1)), 0);
		lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(row, lv_color_white(), LV_STATE_PRESSED);
		p.labels[i] = lv_label_create(row);
		lv_label_set_text_fmt(p.labels[i], "row %d", i);
		lv_obj_center(p.labels[i]);
		if (counted)
			lv_obj_add_event_cb(row, count, LV_EVENT_DRAW_MAIN, NULL);
		p.rows[i] = row;
	}
	lv_obj_update_layout(p.page);
	return p;
}

static void run_for(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		osal_sleep_ms(5);
		gui_step();
	}
}

/* Whether both pages look the same; line is the check's */
static void check_same(const struct page *p, const struct page *plain, int line)
{
	lv_draw_buf_t *a = lv_snapshot_take(p->page, LV_COLOR_FORMAT_RGB565);
	lv_draw_buf_t *b = lv_snapshot_take(plain->page, LV_COLOR_FORMAT_RGB565);
	int bad = 0, first = -1;

	CHECK(a != NULL && b != NULL);
	if (a && b) {
		for (uint32_t y = 0; y < a->header.h; y++) {
			if (!memcmp(lv_draw_buf_goto_xy(a, 0, y), lv_draw_buf_goto_xy(b, 0, y),
				    a->header.w * 2))
				continue;
			first = first < 0 ? (int)y : first;
			bad++;
		}
		if (bad)
			printf("line %d: %d rows differ, from %d on, scrolled by %d and %d\n", line,
			       bad, first, (int)lv_obj_get_scroll_y(p->list),
			       (int)lv_obj_get_scroll_y(plain->list));
		CHECK_EQ(bad, 0);
	}
	if (a)
		lv_draw_buf_destroy(a);
	if (b)
		lv_draw_buf_destroy(b);
}
#define SAME(p, plain) check_same(p, plain, __LINE__)

static void scroll_to(const struct page *p, const struct page *plain, int32_t y)
{
	lv_obj_scroll_to_y(p->list, y, LV_ANIM_OFF);
	lv_obj_scroll_to_y(plain->list, y, LV_ANIM_OFF);
}

static uint32_t children(const struct page *p)
{
	return lv_obj_get_child_count(p->list);
}

/* A scroll in steps of all sizes, both ways, past both ends, over many heights of the picture */
static void check_steps(const struct page *p, const struct page *plain)
{
	static const int16_t at[] = { 3,   10,	50,  51, 149, 150, 151, 299, 300, 301, 430, 300,
				      160, 150, 149, 20, 0,   -1,  -37, 5,   600, 90,  0 };
	size_t bytes = gui_surface_bytes();
	unsigned before;

	for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
		scroll_to(p, plain, at[i]);
		SAME(p, plain);
	}
	CHECK_EQ(children(p), ROWS + 1);
	CHECK(gui_surface_bytes() > bytes);

	/* A step of 10 px draws the one or two rows it uncovers, for the picture alone */
	scroll_to(p, plain, 100);
	gui_step();
	before = drawn;
	for (int y = 110; y <= 200; y += 10) {
		scroll_to(p, plain, y);
		run_for(CONFIG_LV_DEF_REFR_PERIOD);
	}
	printf("ten steps of a row's quarter: %u rows drawn\n", drawn - before);
	CHECK(drawn - before >= 2 && drawn - before <= 20);
	SAME(p, plain);

	/* It goes once the list rests, and LVGL draws the list as before */
	run_for(REST_MS);
	CHECK_EQ(children(p), ROWS);
	CHECK_EQ(gui_surface_bytes(), bytes);
	SAME(p, plain);
}

/* Past an end there is the ground, for as far as the content is gone, and the rows come back whole.
 * lv_obj_scroll_by() goes past an end, which lv_obj_scroll_to_y() does not */
static void check_past(const struct page *p, const struct page *plain)
{
	static const int16_t to[] = { -5, -20, -49, -LIST_H, -30, 0, 7 };
	int32_t most;

	scroll_to(p, plain, 0);
	most = lv_obj_get_scroll_bottom(p->list);
	for (int end = 0; end < 2; end++) {
		for (unsigned i = 0; i < sizeof(to) / sizeof(to[0]); i++) {
			int32_t y = end ? most - to[i] : to[i];
			unsigned before = drawn;
			lv_area_t list;
			lv_draw_buf_t *shot;

			lv_obj_scroll_by(p->list, 0, lv_obj_get_scroll_y(p->list) - y, LV_ANIM_OFF);
			lv_obj_scroll_by(plain->list, 0, lv_obj_get_scroll_y(plain->list) - y,
					 LV_ANIM_OFF);
			CHECK_EQ(lv_obj_get_scroll_y(p->list), y);
			/* Going farther out draws nothing of the content */
			if (i > 0 && i < 4)
				CHECK_EQ(drawn, before);
			SAME(p, plain);
			CHECK(gui_surface_bytes() > 0);
			if (to[i] != -LIST_H)
				continue;
			/* All of it gone: the list is one plain color, from edge to edge */
			shot = lv_snapshot_take(p->page, LV_COLOR_FORMAT_RGB565);
			lv_obj_get_coords(p->list, &list);
			for (int32_t y2 = LIST_Y; shot && y2 < LIST_Y + LIST_H; y2 += 7)
				CHECK_EQ(memcmp(lv_draw_buf_goto_xy(shot, 0, (uint32_t)y2),
						lv_draw_buf_goto_xy(shot, 0, LIST_Y - 1), 200),
					 0);
			CHECK(shot != NULL);
			if (shot)
				lv_draw_buf_destroy(shot);
		}
	}
	run_for(REST_MS);
}

/* The picture of a list that is to go on stays though it rests, and no longer than that */
static void check_kept(const struct page *p, const struct page *plain)
{
	unsigned before;

	scroll_to(p, plain, 20);
	gui_scroll_keep(p->list, 2 * REST_MS);
	run_for(REST_MS);
	CHECK(gui_surface_bytes() > 0);
	CHECK_EQ(children(p), ROWS + 1);
	/* So that the next step draws no more than any other */
	before = drawn;
	scroll_to(p, plain, 24);
	CHECK(drawn - before <= 1);
	SAME(p, plain);
	run_for(2 * REST_MS);
	CHECK_EQ(gui_surface_bytes(), 0);
	/* Another list's is another's */
	scroll_to(p, plain, 30);
	gui_scroll_keep(plain->list, 2 * REST_MS);
	run_for(REST_MS);
	CHECK_EQ(gui_surface_bytes(), 0);
	SAME(p, plain);
}

/* What changes while the list moves shows with the next frame */
static void check_changes(const struct page *p, const struct page *plain)
{
	const struct page *both[] = { p, plain };

	scroll_to(p, plain, 60);
	gui_step();
	for (int i = 0; i < 2; i++) {
		lv_label_set_text(both[i]->labels[2], "changed");
		lv_obj_add_state(both[i]->rows[3], LV_STATE_PRESSED);
	}
	/* At once, though the picture is behind */
	SAME(p, plain);
	scroll_to(p, plain, 71);
	run_for(CONFIG_LV_DEF_REFR_PERIOD);
	SAME(p, plain);
	for (int i = 0; i < 2; i++) {
		lv_obj_remove_state(both[i]->rows[3], LV_STATE_PRESSED);
		lv_obj_set_height(both[i]->rows[1], ROW_H + 25);
	}
	scroll_to(p, plain, 55);
	run_for(CONFIG_LV_DEF_REFR_PERIOD);
	SAME(p, plain);
	/* One more row, and the look of all of them */
	for (int i = 0; i < 2; i++) {
		lv_obj_delete(both[i]->rows[4]);
		lv_obj_set_style_pad_row(both[i]->list, GAP + 3, 0);
	}
	run_for(CONFIG_LV_DEF_REFR_PERIOD);
	SAME(p, plain);
	/* The ground */
	for (int i = 0; i < 2; i++)
		lv_obj_set_style_bg_color(both[i]->page, lv_color_hex(0x302010), 0);
	run_for(CONFIG_LV_DEF_REFR_PERIOD);
	SAME(p, plain);
	run_for(REST_MS);
	SAME(p, plain);
}

/* A list that changes all over in every frame is drawn as before until it rests */
static void check_busy(const struct page *p, const struct page *plain)
{
	for (int i = 0; i < 6; i++) {
		lv_obj_set_style_text_opa(p->list, i % 2 ? LV_OPA_COVER : LV_OPA_50, 0);
		scroll_to(p, plain, 30 + i);
		run_for(CONFIG_LV_DEF_REFR_PERIOD);
	}
	CHECK_EQ(gui_surface_bytes(), 0);
	SAME(p, plain);
	run_for(REST_MS);
	CHECK_EQ(children(p), children(plain));
	scroll_to(p, plain, 50);
	SAME(p, plain);
	run_for(REST_MS);
}

/* Drawn while a finger is on the list, so that the first step of a scroll draws a step's rows */
static void check_ahead(const struct page *p, const struct page *plain)
{
	unsigned before;

	scroll_to(p, plain, 0);
	run_for(REST_MS);
	CHECK_EQ(gui_surface_bytes(), 0);
	gui_scroll_touch(p->labels[1], false);
	CHECK(gui_surface_bytes() > 0);
	run_for(30);
	CHECK_EQ(children(p), children(plain));
	before = drawn;
	scroll_to(p, plain, 10);
	CHECK(drawn - before <= 2);
	SAME(p, plain);
	run_for(REST_MS);
	/* A touch that no scroll follows leaves nothing */
	gui_scroll_touch(p->rows[1], false);
	run_for(REST_MS);
	CHECK_EQ(gui_surface_bytes(), 0);
	gui_scroll_touch(p->page, false);
	gui_scroll_touch(NULL, false);
	CHECK_EQ(gui_surface_bytes(), 0);
}

/* The picture makes room for another surface, and the list goes on without */
static void check_room(const struct page *p, const struct page *plain)
{
	gui_surface_t all[16] = { 0 };
	unsigned n = 0;

	scroll_to(p, plain, 20);
	SAME(p, plain);
	while (n < 16 && (all[n] = gui_capture(lv_screen_active(), LV_COLOR_FORMAT_ARGB8888)) != 0)
		n++;
	CHECK(n > 0 && n < 16);
	SAME(p, plain);
	scroll_to(p, plain, 40);
	run_for(CONFIG_LV_DEF_REFR_PERIOD);
	SAME(p, plain);
	while (n)
		gui_surface_put(all[--n]);
	scroll_to(p, plain, 45);
	SAME(p, plain);
	run_for(REST_MS);
	CHECK_EQ(gui_surface_bytes(), 0);
}

/* A ground that is not one color, or something between, and the list is drawn as before */
static void check_grounds(const struct page *p, const struct page *plain)
{
	lv_obj_t *behind;

	lv_obj_set_style_bg_grad_dir(p->page, LV_GRAD_DIR_VER, 0);
	scroll_to(p, plain, 10);
	CHECK_EQ(gui_surface_bytes(), 0);
	lv_obj_set_style_bg_grad_dir(p->page, LV_GRAD_DIR_NONE, 0);
	lv_obj_set_style_opa(p->page, LV_OPA_50, 0);
	scroll_to(p, plain, 20);
	CHECK_EQ(gui_surface_bytes(), 0);
	lv_obj_set_style_opa(p->page, LV_OPA_COVER, 0);
	behind = lv_obj_create(p->page);
	lv_obj_move_to_index(behind, 0);
	lv_obj_set_pos(behind, 0, LIST_Y);
	lv_obj_update_layout(p->page);
	scroll_to(p, plain, 30);
	CHECK_EQ(gui_surface_bytes(), 0);
	lv_obj_delete(behind);
	lv_obj_set_style_border_width(p->list, 2, 0);
	scroll_to(p, plain, 20);
	CHECK_EQ(gui_surface_bytes(), 0);
	lv_obj_set_style_border_width(p->list, 0, 0);
	scroll_to(p, plain, 40);
	SAME(p, plain);
}

void test_scroll(void)
{
	/* On a screen that is not shown: all LVGL is told to draw again is of the other one */
	lv_obj_t *aside = lv_obj_create(NULL);
	struct page plain = make(aside, false), p = make(lv_screen_active(), true);

	gui_step();
	CHECK_EQ(gui_surface_bytes(), 0);
	CHECK(gui_scroll_picture(p.list));
	check_steps(&p, &plain);
	check_past(&p, &plain);
	check_kept(&p, &plain);
	check_changes(&p, &plain);
	check_busy(&p, &plain);
	check_ahead(&p, &plain);
	check_room(&p, &plain);
	check_grounds(&p, &plain);
	/* Deleted while it moves */
	lv_obj_delete(p.page);
	CHECK_EQ(gui_surface_bytes(), 0);
	lv_obj_delete(aside);
	gui_step();
}
