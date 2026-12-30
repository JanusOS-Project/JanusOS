// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: a pointer whose points wait in a queue. Points are reported first, then LVGL reads
 * the pointer once, as it would some ms later; a page the size of the screen notes what it got
 * from LVGL, in order.
 */
#include "harness.h"

#include "screen/pointer.h"

#include <string.h>

#define MAX 80

static struct {
	int n;
	lv_event_code_t code[MAX];
	lv_point_t at[MAX];
	int clicks;
} s_got;

static void on_page(lv_event_t *e)
{
	lv_event_code_t code = lv_event_get_code(e);

	if (code == LV_EVENT_CLICKED)
		s_got.clicks++;
	if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING && code != LV_EVENT_RELEASED)
		return;
	if (s_got.n < MAX) {
		s_got.code[s_got.n] = code;
		lv_indev_get_point(lv_indev_active(), &s_got.at[s_got.n]);
	}
	s_got.n++;
}

static void reset(void)
{
	memset(&s_got, 0, sizeof(s_got));
}

static bool got(int i, lv_event_code_t code, int32_t x, int32_t y)
{
	return i < s_got.n && s_got.code[i] == code && s_got.at[i].x == x && s_got.at[i].y == y;
}

void test_pointer(void)
{
	struct gui_pointer *p = gui_pointer_create(lv_display_get_default());
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int32_t h = lv_display_get_vertical_resolution(lv_display_get_default());
	lv_obj_t *page = lv_obj_create(lv_screen_active());
	lv_indev_t *indev;
	int presses, i;

	CHECK(gui_pointer_create(NULL) == NULL);
	CHECK(p != NULL);
	if (p == NULL)
		return;
	indev = gui_pointer_indev(p);
	gui_pointer_report(NULL, 1, 1, true);
	lv_obj_remove_style_all(page);
	lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
	lv_obj_set_scrollable(page, false);
	lv_obj_add_event_cb(page, on_page, LV_EVENT_ALL, NULL);
	lv_obj_update_layout(page);

	/* Down and on before a read: the read has the point it went down at, then the others */
	reset();
	gui_pointer_report(p, 20, 100, true);
	gui_pointer_report(p, 36, 100, true);
	gui_pointer_report(p, 52, 100, true);
	lv_indev_read(indev);
	CHECK(got(0, LV_EVENT_PRESSED, 20, 100));
	CHECK(got(1, LV_EVENT_PRESSING, 20, 100));
	CHECK(got(2, LV_EVENT_PRESSING, 36, 100));
	CHECK(got(3, LV_EVENT_PRESSING, 52, 100));
	gui_pointer_report(p, 52, 100, false);
	lv_indev_read(indev);
	CHECK(got(s_got.n - 1, LV_EVENT_RELEASED, 52, 100));

	/* Down and up between two reads: a tap all the same */
	reset();
	gui_pointer_report(p, 100, 100, true);
	gui_pointer_report(p, 100, 100, false);
	lv_indev_read(indev);
	CHECK_EQ(s_got.clicks, 1);
	CHECK(got(0, LV_EVENT_PRESSED, 100, 100));

	/* Read with none waiting: where it was, up */
	reset();
	lv_indev_read(indev);
	CHECK_EQ(s_got.n, 0);

	/* Past the edges: at the edges */
	reset();
	gui_pointer_report(p, -5, h + 40, true);
	gui_pointer_report(p, w + 40, -5, false);
	lv_indev_read(indev);
	CHECK(got(0, LV_EVENT_PRESSED, 0, h - 1));
	CHECK(got(s_got.n - 1, LV_EVENT_RELEASED, w - 1, 0));

	/* More moves than there is room for: the newest are kept, and down and up */
	reset();
	gui_pointer_report(p, 10, 10, true);
	for (i = 1; i <= 2 * CONFIG_JANUS_SCREEN_POINTER_QUEUE_LEN; i++)
		gui_pointer_report(p, 10 + i, 10, true);
	gui_pointer_report(p, 10 + i, 10, false);
	lv_indev_read(indev);
	/*
	 * LVGL has the point it went down at pressing too, then the moves that fit beside the down
	 * and the up, the newest, the last one before up
	 */
	CHECK(got(0, LV_EVENT_PRESSED, 10, 10));
	CHECK(got(1, LV_EVENT_PRESSING, 10, 10));
	CHECK(got(2, LV_EVENT_PRESSING, 10 + i - (CONFIG_JANUS_SCREEN_POINTER_QUEUE_LEN - 2), 10));
	CHECK(got(s_got.n - 2, LV_EVENT_PRESSING, 10 + i - 1, 10));
	CHECK(got(s_got.n - 1, LV_EVENT_RELEASED, 10 + i, 10));
	CHECK_EQ(s_got.n, CONFIG_JANUS_SCREEN_POINTER_QUEUE_LEN + 1);

	/*
	 * More taps than there is room for, all downs and ups: the newest down and up go together
	 * to make room, so the finger ends up, and the first and the last taps are there
	 */
	reset();
	for (i = 0; i < CONFIG_JANUS_SCREEN_POINTER_QUEUE_LEN; i++) {
		gui_pointer_report(p, 100 + i, 50, true);
		gui_pointer_report(p, 100 + i, 50, false);
	}
	lv_indev_read(indev);
	presses = 0;
	for (int k = 0; k < s_got.n && k < MAX; k++)
		presses += s_got.code[k] == LV_EVENT_PRESSED;
	CHECK_EQ(presses, s_got.clicks);
	CHECK(presses >= CONFIG_JANUS_SCREEN_POINTER_QUEUE_LEN / 2 - 1);
	CHECK(got(0, LV_EVENT_PRESSED, 100, 50));
	CHECK(got(s_got.n - 1, LV_EVENT_RELEASED, 100 + CONFIG_JANUS_SCREEN_POINTER_QUEUE_LEN - 1,
		  50));
	CHECK(lv_indev_get_state(indev) == LV_INDEV_STATE_RELEASED);

	lv_obj_delete(page);
}
