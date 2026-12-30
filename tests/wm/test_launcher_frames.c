// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the frames the launcher opens with. They show the grid as it was captured, up to the
 * last one, and the grid paints itself only once something changes. What the display has been
 * given is kept, to be compared with the same screen drawn anew. The root is the strip
 * test_input_layers() leaves, with the root layer on top.
 */
#include "harness.h"
#include "datacenter/topics/time.h"
#include "gui/compositor.h"
#include "gui/gui.h"
#include "gui/honeycomb.h"
#include "gui/motion.h"
#include "gui/transition.h"
#include "osal/mem.h"
#include "wm/input.h"
#include "wm/launcher.h"
#include "wm/layer.h"
#include "launcher/model.h"
#include <string.h>

static const struct wm_input s_press = { .kind = WM_INPUT_CROWN_PRESS };

/* What the display shows, w by h */
static uint16_t *s_panel;
static int s_w, s_h;

/* Frames with a backdrop that has to be blended over all of the screen */
static unsigned s_blended;

static void keep(const lv_area_t *area, const uint8_t *px)
{
	int w = lv_area_get_width(area);
	uint32_t stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);

	for (int y = area->y1; y <= area->y2; y++, px += stride)
		memcpy(s_panel + y * s_w + area->x1, px, w * sizeof(*s_panel));
}

static void look_at_backdrop(void)
{
	lv_obj_t *canvas = lv_obj_get_child(lv_screen_active(), -1);
	lv_opa_t opa = canvas ? lv_obj_get_style_bg_opa(canvas, LV_PART_MAIN) : LV_OPA_TRANSP;

	s_blended += opa != LV_OPA_TRANSP && opa != LV_OPA_COVER;
}

static bool on_top(const char *name)
{
	const struct layer *top = layer_top();

	return top && !strcmp(top->name, name);
}

static unsigned icons_drawn(void)
{
	struct launcher_cache_stats s = launcher_cache_read();

	return s.hits + s.misses;
}

/* How many pixels of the display are not what the screen looks like drawn anew */
static unsigned stale(void)
{
	size_t size = (size_t)s_w * s_h * sizeof(*s_panel);
	uint16_t *shown = osal_malloc(size);
	unsigned n = 0;

	CHECK(shown != NULL);
	if (!shown)
		return 0;
	memcpy(shown, s_panel, size);
	lv_obj_invalidate(lv_screen_active());
	run_for(60);
	for (int i = 0; i < s_w * s_h; i++)
		n += shown[i] != s_panel[i];
	osal_free(shown);
	return n;
}

/* Bytes of the surfaces there are, without the picture kept for the next opening */
static size_t kept(void)
{
	return gui_surface_bytes() - launcher_standby_read().bytes;
}

/* Until the launcher is still and its last frame is drawn */
static void still(void)
{
	for (int i = 0; i < 2000 && launcher_animating(); i++)
		run_for(5);
	CHECK(!launcher_animating());
	run_for(60);
}

/* Until the launcher at rest has made all the tiles it has room for */
static void warmed(void)
{
	unsigned entries, before = 0;

	for (int i = 0; i < 100; i++) {
		run_for(100);
		entries = launcher_cache_read().entries;
		if (entries && entries == before)
			return;
		before = entries;
	}
	CHECK(false);
}

/*
 * Open the menu with a crown press, or close it, until it is still and its last frame is drawn.
 * Returns how many icons were drawn after the capture. With a language, it comes into use on the
 * way
 */
static unsigned press(const char *language)
{
	unsigned captured = 0;
	bool moving = false;

	CHECK(wm_input(&s_press));
	for (int i = 0; i < 2000 && (launcher_animating() || !i); i++) {
		run_for(5);
		if (moving || launcher_viewport().reveal < 0)
			continue;
		moving = true;
		captured = icons_drawn();
		if (language)
			publish_language(language);
	}
	CHECK(!launcher_animating());
	run_for(60);
	return icons_drawn() - captured;
}

/* A refresh that comes due between two steps of the grid's own motion takes one itself: none in
 * the zoom after a turn of the crown shows the grid where it was on the one before */
static void zoom_steps(void)
{
	static const struct wm_input turn = { .kind = WM_INPUT_CROWN_TURN,
					      .steps = -8,
					      .phases = -32 };
	lv_display_t *disp = lv_display_get_default();
	int from = launcher_viewport().zoom;
	unsigned painted;

	/* Each icon has its tile then, and none has to be painted while the grid moves */
	warmed();
	painted = launcher_cache_read().misses;
	CHECK(wm_input(&turn));
	/* Until it moves by more than one step of the zoom in the time between two of its own */
	run_for(60);
	for (int i = 0; i < 6; i++) {
		int zoom;

		gui_step();
		lv_refr_now(disp);
		osal_sleep_ms(4);
		zoom = launcher_viewport().zoom;
		lv_timer_resume(lv_display_get_refr_timer(disp));
		lv_timer_ready(lv_display_get_refr_timer(disp));
		gui_step();
		CHECK(launcher_viewport().zoom < zoom);
	}
	CHECK(launcher_viewport().zoom < from);
	CHECK_EQ(launcher_cache_read().misses, painted);
	/* It comes to rest, and nothing of it goes on */
	run_for(2000);
	CHECK_EQ(launcher_viewport().zoom, from);
	CHECK(!gui_motion_busy());
}

/* A finger drags the grid, throws it, stops it in its slide and lets go: at rest nothing is left
 * on the display of the icons as they are drawn while it moves */
static void dragged(void)
{
	int x = s_w / 2, y = s_h / 2;

	swipe(x, y + 40, 0, -60, 5, 16, true);
	CHECK(launcher_viewport().y < 0);
	swipe(x, y - 20, 0, 60, 3, 12, false);
	run_for(40);
	CHECK(gui_motion_busy());
	finger(0, x, y, true);
	run_for(30);
	finger(0, x, y + 12, true);
	finger(0, x, y + 12, false);
	run_for(1500);
	CHECK(!gui_motion_busy());
	CHECK_EQ(stale(), 0);
	/* Closed in the slide of another throw: the picture kept of it is as at rest */
	swipe(x, y - 20, 0, 60, 3, 12, false);
	run_for(40);
	CHECK(gui_motion_busy());
	press(NULL);
	CHECK(on_top("root"));
	press(NULL);
	CHECK(on_top("launcher"));
	CHECK_EQ(stale(), 0);
}

/* The clock shows another minute from here on */
static void next_minute(void)
{
	struct dc_time_clock now = { 0 };

	dc_read(&dc_time_clock, &now, sizeof(now));
	now.minute = (now.minute + 1) % 60;
	CHECK_EQ(dc_publish(&dc_time_clock, &now, sizeof(now)), DC_OK);
	run_for(20);
}

/* Until the launcher is still. Returns how many icons were painted for the frames before its last,
 * those in which it moves */
static unsigned painted_moving(void)
{
	unsigned from = launcher_cache_read().misses, last = from;

	for (int i = 0; i < 2000 && launcher_animating(); i++) {
		last = launcher_cache_read().misses;
		run_for(5);
	}
	CHECK(!launcher_animating());
	return last - from;
}

/* An app opened from the grid and left again. When a small area is drawn again under the finger,
 * all of the grid is, as while it moves: no part of it as it was at rest is left beside that. And
 * nothing of how it moves is left once the circle has closed. The icon slides to the
 * middle first: those that come into view have their tiles too. With clock, that shows the next
 * minute as the grid slides, and another under the app, and has a tile of it at once. */
static void app_and_back(bool clock)
{
	struct launcher_model model = { 0 };
	struct honey_cell c = { 0 };
	lv_area_t part;

	CHECK(launcher_model_open(&model, apps_catalog(), s_w, s_h));
	CHECK(honey_cell_at(&model.grid, 2, &c));
	launcher_model_close(&model);
	finger(0, c.x, c.y, true);
	run_for(60);
	part = (lv_area_t){ c.x, c.y, c.x + 3, c.y + 3 };
	lv_obj_invalidate_area(lv_screen_active(), &part);
	run_for(60);
	CHECK_EQ(stale(), 0);
	finger(0, c.x, c.y, false);
	run_for(60);
	CHECK(launcher_animating());
	if (clock)
		next_minute();
	CHECK_EQ(painted_moving(), 0);
	still();
	CHECK(!on_top("launcher"));
	if (clock)
		next_minute();
	run_for(100);
	CHECK(wm_input(&s_press));
	run_for(20);
	CHECK_EQ(painted_moving(), 0);
	still();
	CHECK(on_top("launcher"));
	CHECK_EQ(stale(), 0);
}

/* Keep what the display shows from here on, with the root on top. False without memory for it. */
static bool watch(void)
{
	lv_display_t *disp = lv_display_get_default();

	s_w = lv_display_get_horizontal_resolution(disp);
	s_h = lv_display_get_vertical_resolution(disp);
	s_panel = osal_malloc((size_t)s_w * s_h * sizeof(*s_panel));
	CHECK(s_panel != NULL);
	CHECK(on_top("root"));
	if (!s_panel || !on_top("root"))
		return false;
	flush_hook = keep;
	lv_obj_invalidate(lv_screen_active());
	run_for(60);
	return true;
}

static void unwatch(void)
{
	flush_hook = NULL;
	osal_free(s_panel);
	s_panel = NULL;
}

/* Apart from the others and after the tests that need there to be no clock yet */
void test_launcher_clock(void)
{
	if (!watch())
		return;
	press(NULL);
	CHECK(on_top("launcher"));
	warmed();
	app_and_back(true);
	press(NULL);
	CHECK(on_top("root"));
	unwatch();
}

void test_launcher_frames(void)
{
	size_t surfaces;

	if (!watch())
		return;
	surfaces = kept();

	/* No icon is drawn again for a frame of the opening, the last one included */
	s_blended = 0;
	frame_hook = look_at_backdrop;
	CHECK_EQ(press(NULL), 0);
	frame_hook = NULL;
	CHECK_EQ(s_blended, 0);
	CHECK(on_top("launcher"));
	/* The capture is given back, and what it left on the display is what the grid paints */
	CHECK_EQ(kept(), surfaces);
	CHECK_EQ(stale(), 0);
	CHECK_EQ(kept(), surfaces);
	zoom_steps();
	CHECK_EQ(stale(), 0);
	app_and_back(false);
	dragged();
	launcher_reclaim();
	press(NULL);
	CHECK(on_top("root"));
	CHECK_EQ(stale(), 0);

	/* The titles' letters change while the capture is shown: the grid is painted with them */
	CHECK(press("zh") > 0);
	CHECK(on_top("launcher"));
	CHECK_EQ(kept(), surfaces);
	CHECK_EQ(stale(), 0);
	press(NULL);
	CHECK(on_top("root"));
	/* The page in the middle has been built again, and shows for a while that it scrolls */
	run_for(1600);
	CHECK_EQ(stale(), 0);

	publish_language("en");
	run_for(200);
	unwatch();
}
