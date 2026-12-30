// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the system notice (wm/overlay/notice.h), over the surface tsurface's page under,
 * whose lower half is a button that publishes under on the surface's topic. The notice is shown
 * only with the screen on, translated, near the bottom on LVGL's top layer, in one line; a newer
 * one replaces it and starts its 1.2 s again; it goes by itself, and as the screen turns off. It
 * takes no input, and is no layer: a tap on it reaches the page under it. A text it cannot take,
 * a template that does not compile, is refused while one is shown, which goes.
 */
#include "harness.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "overlay/notice.h"
#include "runtime/abi.h"
#include "wm/layer.h"

#include <string.h>

#define LONG_TEXT "A notice much too long to be shown whole on one line"
/* A template that names no subject there is: the label cannot be bound to it */
#define BAD_TEXT "{no/such.field}"

/* How many times under was published, taken on the test's executor, which the runner runs */
static unsigned int s_unders;

static void on_event(const struct dc_topic *t, const void *data, void *user)
{
	const struct rtm_event *ev = data;

	(void)t;
	(void)user;
	if (strcmp(ev->callback, "under") == 0)
		s_unders++;
}

static void kick(void *user)
{
	(void)user;
}

/* The screen in that state, delivered by the gui's executor */
static void screen(enum dc_screen_state state)
{
	struct dc_system_screen s = { .state = (uint8_t)state };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
	run_for(10);
}

/* The notice on the top layer, the one child more than it has without, or NULL */
static lv_obj_t *notice(uint32_t without)
{
	uint32_t n = lv_obj_get_child_count(lv_layer_top());

	return n == without + 1 ? lv_obj_get_child(lv_layer_top(), (int32_t)without) : NULL;
}

/* The notice, once its page is staged and it is built; NULL after half a second without */
static lv_obj_t *arrived(uint32_t without)
{
	for (int i = 0; i < 100 && notice(without) == NULL; i++)
		run_for(5);
	return notice(without);
}

static lv_obj_t *label_of(lv_obj_t *view)
{
	return view != NULL ? lv_obj_find_by_name(view, "text") : NULL;
}

static const char *text_of(lv_obj_t *view)
{
	lv_obj_t *label = label_of(view);

	return label != NULL ? lv_label_get_text(label) : "(none)";
}

static lv_obj_tree_walk_res_t clickable_cb(lv_obj_t *obj, void *user)
{
	if (lv_obj_is_clickable(obj))
		(*(int *)user)++;
	return LV_OBJ_TREE_WALK_NEXT;
}

/* Near the bottom, in the middle, nothing of it to take a press, no layer of its own, and a
 * finger's tap at its centre goes to the button under it */
static void untouchable(lv_obj_t *view, size_t layers, const struct layer *top, dc_exec_t ex)
{
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int32_t h = lv_display_get_vertical_resolution(lv_display_get_default());
	int clickable = 0;
	unsigned int before = s_unders;
	lv_area_t at;
	lv_point_t centre;

	lv_obj_update_layout(view);
	lv_obj_get_coords(view, &at);
	centre = (lv_point_t){ (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2 };
	CHECK(at.y2 < h && at.y1 > h / 2);
	CHECK(centre.x >= w / 2 - 1 && centre.x <= w / 2);
	CHECK(at.x1 >= 0 && at.x2 < w);
	lv_obj_tree_walk(view, clickable_cb, &clickable);
	CHECK_EQ(clickable, 0);
	CHECK_EQ(layer_count(), layers);
	CHECK(layer_top() == top);

	finger(0, centre.x, centre.y, true);
	finger(50, centre.x, centre.y, false);
	run_for(10);
	dc_exec_run(ex);
	CHECK_EQ(s_unders, before + 1);
	/* The tap went through; the notice is still there */
	CHECK(lv_obj_is_valid(view));
}

/* Shown, then replaced: the same notice with the new text, for 1.2 s from then, one line even
 * when its text is longer than the screen is wide */
static void replaced(uint32_t without, size_t layers, const struct layer *top, dc_exec_t ex)
{
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	lv_obj_t *view, *label;
	lv_area_t at;
	int32_t one_line;
	uint32_t t0, elapsed;

	test_log_watch("notice: ");
	CHECK_EQ(notice_show("@settings.title"), 0);
	view = arrived(without);
	CHECK(view != NULL);
	if (view == NULL)
		return;
	CHECK(strcmp(text_of(view), "Settings") == 0);
	CHECK_EQ(test_log_hits, 1);
	untouchable(view, layers, top, ex);
	label = label_of(view);
	lv_obj_update_layout(view);
	one_line = lv_obj_get_height(label);
	CHECK(one_line > 0);

	/* Most of its time gone, a newer one replaces it, and has its own */
	run_for(NOTICE_MS / 2);
	CHECK(notice(without) == view);
	t0 = osal_time_ms();
	CHECK_EQ(notice_show(LONG_TEXT), 0);
	CHECK(notice(without) == view);
	CHECK(strcmp(text_of(view), LONG_TEXT) == 0);
	lv_obj_update_layout(view);
	lv_obj_get_coords(view, &at);
	CHECK_EQ(lv_obj_get_height(label), one_line);
	CHECK(at.x1 > 0 && at.x2 < w - 1);
	CHECK_EQ(test_log_hits, 2);
	CHECK_EQ(notice_show("@battery.cancel"), 0);
	CHECK(notice(without) == view);
	CHECK(strcmp(text_of(view), "Cancel") == 0);

	/* The first one's time ends; this one stays, for its own 1.2 s, then goes */
	test_log_watch("notice: gone");
	while (notice(without) != NULL && osal_time_ms() - t0 < 2 * NOTICE_MS)
		run_for(5);
	elapsed = osal_time_ms() - t0;
	CHECK(notice(without) == NULL);
	CHECK(elapsed >= NOTICE_MS);
	CHECK(elapsed <= NOTICE_MS + 100);
	CHECK_EQ(test_log_hits, 1);
	CHECK_EQ(lv_obj_get_child_count(lv_layer_top()), without);
}

/*
 * A text the notice cannot take: refused while one is shown, which goes, and the next comes as
 * before; with none shown, it is found once the page is staged, and none comes
 */
static void bad_text(uint32_t without)
{
	CHECK_EQ(notice_show("@settings.title"), 0);
	CHECK(arrived(without) != NULL);
	test_log_watch("notice: cannot show " BAD_TEXT);
	CHECK_EQ(notice_show(BAD_TEXT), -1);
	CHECK(notice(without) == NULL);
	CHECK_EQ(test_log_hits, 1);
	CHECK_EQ(notice_show("@settings.title"), 0);
	CHECK(strcmp(text_of(arrived(without)), "Settings") == 0);
	notice_hide();
	CHECK(notice(without) == NULL);

	test_log_watch("notice: unavailable");
	CHECK_EQ(notice_show(BAD_TEXT), 0);
	for (int i = 0; i < 100 && test_log_hits == 0; i++)
		run_for(5);
	CHECK_EQ(test_log_hits, 1);
	CHECK(notice(without) == NULL);
}

/* The screen off takes the notice away at once, shown or still to come */
static void screen_goes(uint32_t without)
{
	screen(DC_SCREEN_ON);
	CHECK_EQ(notice_show("@settings.title"), 0);
	CHECK(arrived(without) != NULL);
	test_log_watch("notice: gone");
	screen(DC_SCREEN_OFF);
	CHECK(notice(without) == NULL);
	CHECK_EQ(test_log_hits, 1);
	/* Not shown while the screen is not on */
	CHECK_EQ(notice_show("@settings.title"), -1);
	run_for(100);
	CHECK(notice(without) == NULL);

	/* One waiting for its page when the screen goes off never comes */
	screen(DC_SCREEN_ON);
	CHECK_EQ(notice_show("@settings.title"), 0);
	screen(DC_SCREEN_OFF);
	run_for(300);
	CHECK(notice(without) == NULL);
	screen(DC_SCREEN_ON);
}

void test_notice(void)
{
	char too_long[NOTICE_TEXT + 1];
	uint32_t without = lv_obj_get_child_count(lv_layer_top());
	size_t layers = layer_count();
	const struct layer *top = layer_top();
	dc_exec_t ex = dc_exec_create(kick, NULL);
	dc_sub_t sub = ex != NULL ? dc_subscribe(&test_surface_ui, ex, on_event, NULL) : NULL;
	struct pm_page *base = pm_page_build(&test_surface_desc, "under");

	CHECK(sub != NULL && base != NULL);
	notice_start();
	notice_start();
	if (sub != NULL && base != NULL) {
		pm_page_show(base);

		/* With the screen off, nothing is shown */
		screen(DC_SCREEN_OFF);
		CHECK_EQ(notice_show("@settings.title"), -1);
		screen(DC_SCREEN_ON);
		/* Nor what is no text, or more than it holds */
		memset(too_long, 'x', sizeof(too_long) - 1);
		too_long[sizeof(too_long) - 1] = '\0';
		CHECK_EQ(notice_show(NULL), -1);
		CHECK_EQ(notice_show(""), -1);
		CHECK_EQ(notice_show(too_long), -1);
		run_for(100);
		CHECK(notice(without) == NULL);

		replaced(without, layers, top, ex);
		bad_text(without);
		screen_goes(without);
	}
	test_log_watch(NULL);
	notice_hide();
	pm_page_drop(base);
	if (sub != NULL)
		dc_unsubscribe(sub);
	if (ex != NULL)
		CHECK_EQ(dc_exec_delete(ex), 0);
}
