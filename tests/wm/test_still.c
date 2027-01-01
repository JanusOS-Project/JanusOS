// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the pictures a slide back starts with are there before it (gui/still.h), whatever
 * happened to the pages since. Settings' General page over its root, and About over that: at rest
 * the one in front and the one under it have theirs and nothing runs for them. The time goes on,
 * facts change and the language does, on both, of which LVGL does not draw the one under the other;
 * then a finger takes the page back, and what comes in from the left is the page under it as it is
 * now, to the pixel.
 */
#include "harness.h"
#include "settings_pages.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "gui/compositor.h"
#include "gui/gui.h"
#include "gui/text.h"
#include "gui/transition.h"
#include "settings/settings.h"
#include "wm/page_manager.h"

#include <string.h>

/* The scroll indicator of a new page, its fade, and all calm after it with the pictures drawn */
#define REST_MS 2600
#define PAGE	((size_t)PANEL_W * PANEL_H * 2)

static void publish_time(uint8_t hour, uint8_t minute)
{
	struct dc_time_clock t = { .year = 2026,
				   .month = 12,
				   .day = 23,
				   .hour = hour,
				   .minute = minute,
				   .minute_uptime_ms = osal_time_ms() };

	CHECK_EQ(dc_publish(&dc_time_clock, &t, sizeof(t)), DC_OK);
}

static unsigned int timers(void)
{
	unsigned int n = 0;

	for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t))
		n++;
	return n;
}

/* The picture that stands for a page in the slide under way, the one coming in or the other, and
 * whether it shows the page as it is */
static void slid(lv_obj_t *page, bool in, unsigned int line)
{
	lv_obj_t *stage = lv_obj_get_parent(page);
	const lv_draw_buf_t *is = NULL;
	lv_draw_buf_t *want;
	int bad = 0, seen = 0;

	for (uint32_t i = 0; i < lv_obj_get_child_count(stage); i++) {
		lv_obj_t *c = lv_obj_get_child(stage, (int32_t)i);

		/* The one coming in lies over the other */
		if (lv_obj_check_type(c, &lv_image_class) && seen++ == in)
			is = lv_image_get_src(c);
	}
	lv_obj_update_layout(page);
	want = lv_snapshot_take(page, LV_COLOR_FORMAT_RGB565);
	CHECK(is != NULL && want != NULL);
	for (uint32_t y = 0; is && want && y < PANEL_H; y++)
		bad += memcmp(lv_draw_buf_goto_xy(is, 0, y), lv_draw_buf_goto_xy(want, 0, y),
			      PANEL_W * 2) != 0;
	if (bad)
		printf("  line %u: %d rows are not as the page\n", line, bad);
	CHECK_EQ(bad, 0);
	if (want)
		lv_draw_buf_destroy(want);
}

/* A finger beside the title bar takes the page off as far as the pictures can be looked at, and
 * lets it spring back or go. On the list it would have that drawn, too */
static void drag_back(lv_obj_t *under, lv_obj_t *page, bool go, unsigned int line)
{
	size_t bytes = gui_surface_bytes(), depth = pm_depth();

	swipe(5, 50, go ? 220 : 60, 0, 6, 40, true);
	CHECK(tr_busy());
	/* None drawn for it */
	CHECK_EQ(gui_surface_bytes(), bytes);
	slid(under, true, line);
	slid(page, false, line);
	finger(120, 5 + (go ? 220 : 60), 50, false);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK(!tr_busy());
	CHECK_EQ(pm_depth(), go ? depth - 1 : depth);
}

void test_still_pages(void)
{
	size_t bytes = gui_surface_bytes();
	struct pm_page *base;
	lv_obj_t *root, *general, *about;
	unsigned int before;

	publish_language("en");
	publish_time(10, 8);
	base = pm_page_build(&settings_desc, "root");
	CHECK(base != NULL);
	if (base == NULL)
		return;
	root = pm_page_host(base);
	pm_page_show(base);
	run_for(REST_MS);
	before = timers();
	/* The root under it, with its icons on their tiles */
	general = open_page(root, "general");
	CHECK(general != NULL);
	if (general == NULL)
		goto out;
	run_for(REST_MS);
	CHECK_EQ(gui_surface_bytes(), bytes + 2 * PAGE);
	CHECK_EQ(timers(), before);
	publish_time(10, 7);
	run_for(100);
	drag_back(root, general, false, __LINE__);
	run_for(REST_MS);
	about = open_page(general, "about");
	CHECK(about != NULL);
	if (about == NULL)
		goto out;
	run_for(REST_MS);
	CHECK_EQ(gui_surface_bytes(), bytes + 2 * PAGE);
	CHECK_EQ(timers(), before);

	/* The time of both title bars, some of it of another width; nothing runs for it */
	for (int m = 9; m < 13; m++) {
		publish_time((uint8_t)(m == 12 ? 9 : 10), (uint8_t)m);
		run_for(100);
	}
	CHECK_EQ(gui_surface_bytes(), bytes + 2 * PAGE);
	CHECK_EQ(timers(), before);
	drag_back(general, about, false, __LINE__);
	/* All texts of both, and their fonts, which come later than the change */
	publish_language("zh");
	run_for(REST_MS);
	drag_back(general, about, false, __LINE__);
	/* At once after a change, before anything is calm */
	publish_language("en");
	run_for(60);
	CHECK(gui_text_settled(general));
	drag_back(general, about, false, __LINE__);
	/* The list of the page in front has moved */
	swipe(200, 400, 0, -120, 6, 20, false);
	run_for(REST_MS);
	CHECK_EQ(gui_surface_bytes(), bytes + 2 * PAGE);
	publish_time(23, 59);
	run_for(50);
	drag_back(general, about, true, __LINE__);
out:
	pm_unwind();
	pm_page_drop(base);
	CHECK_EQ(gui_surface_bytes(), bytes);
}
