// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the picture of the page that a turn of the crown opens from the launcher's grid. It is
 * there before the zoom has got to where it shows, however fast the turn and however soon after
 * the press that opens the menu, and shows the page as it is now. One that comes late, of a page
 * that had to be built first, starts as large as the icon. And where the grid is once a page has
 * gone back into its icon, in a group of icons that is seen whole as in one that is panned.
 *
 * Built apart from the other groups (testcase.yaml, janus.wm.turn), with a strip that has a watch
 * face, and on a display that keeps LVGL waiting as the watch's does: a frame takes a while to
 * draw, its transfer a whole scan of the panel, and the next one waits for that inside LVGL's
 * refresh. All of it is slept, which the gui thread cannot tell from work, and the emulator has
 * for nothing. A zoom, which changes every frame, then fills every scan, and leaves queued steps no
 * room. The turns are made up.
 */
#include "harness.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/time.h"
#include "gui/compositor.h"
#include "gui/face.h"
#include "gui/gui.h"
#include "gui/honeycomb.h"
#include "gui/preload.h"
#include "launcher/model.h"
#include "osal/mem.h"
#include "src/misc/lv_timer_private.h"
#include "wm/face.h"
#include "wm/input.h"
#include "wm/launcher.h"
#include "wm/layer.h"
#include "wm/navigation.h"
#include "wm/root.h"
#include "wm/wm.h"

#include <limits.h>
#include <string.h>
#include <zephyr/kernel.h>

/* The watch's panel, its scan, and what a frame of the moving grid and a row of a page take it */
#define PANEL_W 410
#define PANEL_H 494
#define SCAN_US 17500
#define GRID_US 10000
#define ROW_US	70
/* The zoom from which on the page has to show: a little past the first at which it does */
#define SHOWS_AT 270
/* The page grows by some 25 px in a frame as it opens; more than this at once is a jump */
#define JUMP 100

static const struct wm_input s_press = { .kind = WM_INPUT_CROWN_PRESS };
static const struct root_entry s_strip[] = {
	ROOT_SYS(&face_page), ROOT_APP("hello0"), ROOT_APP("hello1"),
	ROOT_APP("hello2"),   ROOT_APP("hello3"),
};

/* The page over the grid: what the launcher gave the compositor, and what the frames showed */
static struct {
	bool there;
	struct gui_transform at;
	/* Pictures given, the zoom as the last came, and how many rows of it are not the page's */
	unsigned pictures, bad;
	int zoom;
	/* The radius in the last frame, and the most it grew by from one to the next */
	int radius, jump;
	/* Frames past SHOWS_AT, and those of them without the page */
	unsigned due, missing;
} s_page;

/* The page a picture is compared with, NULL for none */
static lv_obj_t *s_like;
static uint8_t *s_fresh;
/* Rows of pages drawn into pictures, but not for a comparison, and frames */
static unsigned s_rows, s_frames;
static bool s_comparing;
static size_t s_peak;

bool __real_gui_scene_snapshot(struct gui_scene *s, unsigned i, gui_surface_t image);
bool __wrap_gui_scene_snapshot(struct gui_scene *s, unsigned i, gui_surface_t image);
bool __real_gui_scene_move(struct gui_scene *s, unsigned i, const struct gui_transform *to);
bool __wrap_gui_scene_move(struct gui_scene *s, unsigned i, const struct gui_transform *to);
void __real_gui_scene_remove(struct gui_scene *s, unsigned i);
void __wrap_gui_scene_remove(struct gui_scene *s, unsigned i);
void __real_lv_obj_redraw(lv_layer_t *layer, lv_obj_t *obj);
void __wrap_lv_obj_redraw(lv_layer_t *layer, lv_obj_t *obj);

/* How many rows of a picture are not what the page looks like drawn now */
static unsigned differs(gui_surface_t id, lv_obj_t *page)
{
	const lv_draw_buf_t *is = gui_surface_image(id);
	uint32_t stride = lv_draw_buf_width_to_stride(PANEL_W, LV_COLOR_FORMAT_RGB565);
	bool hidden = lv_obj_is_hidden(page);
	lv_draw_buf_t want;
	unsigned n = 0;

	if (is->header.w != PANEL_W || is->header.h != PANEL_H)
		return PANEL_H;
	lv_draw_buf_init(&want, PANEL_W, PANEL_H, LV_COLOR_FORMAT_RGB565, stride, s_fresh,
			 stride * PANEL_H);
	s_comparing = true;
	lv_obj_set_hidden(page, false);
	CHECK_EQ(lv_snapshot_take_to_draw_buf(page, LV_COLOR_FORMAT_RGB565, &want), LV_RESULT_OK);
	lv_obj_set_hidden(page, hidden);
	s_comparing = false;
	for (uint32_t y = 0; y < PANEL_H; y++) {
		if (memcmp(lv_draw_buf_goto_xy(is, 0, y), lv_draw_buf_goto_xy(&want, 0, y),
			   PANEL_W * 2) != 0) {
			if (!n++)
				printf("  the picture is another one from row %u on\n",
				       (unsigned)y);
		}
	}
	return n;
}

/* There is no memory for a picture of a page */
static bool s_no_picture;

/* The launcher's page is the scene's plane 1, through the linker (CMakeLists.txt) */
bool __wrap_gui_scene_snapshot(struct gui_scene *s, unsigned i, gui_surface_t image)
{
	bool taken = !(i == 1 && s_no_picture) && __real_gui_scene_snapshot(s, i, image);

	if (i == 1 && taken) {
		s_page.there = true;
		s_page.pictures++;
		s_page.zoom = launcher_viewport().zoom;
		if (s_like)
			s_page.bad += differs(image, s_like);
	}
	return taken;
}

bool __wrap_gui_scene_move(struct gui_scene *s, unsigned i, const struct gui_transform *to)
{
	if (i == 1)
		s_page.at = *to;
	return __real_gui_scene_move(s, i, to);
}

void __wrap_gui_scene_remove(struct gui_scene *s, unsigned i)
{
	if (i == 1)
		s_page.there = false;
	__real_gui_scene_remove(s, i);
}

/* A part of a picture is drawn: it takes the time it takes the watch */
void __wrap_lv_obj_redraw(lv_layer_t *layer, lv_obj_t *obj)
{
	lv_area_t part = { 0, 0, PANEL_W - 1, PANEL_H - 1 };

	__real_lv_obj_redraw(layer, obj);
	if (s_comparing || !gui_paint_clip(layer, &part))
		return;
	s_rows += (unsigned)lv_area_get_height(&part);
	k_sleep(K_USEC((uint32_t)lv_area_get_height(&part) * ROW_US));
}

static bool on_top(const char *name)
{
	const struct layer *top = layer_top();

	return top && !strcmp(top->name, name);
}

/* When the transfer of the frame before ends, in us of uptime */
static uint64_t s_done;

static void draw_frame(lv_event_t *e)
{
	(void)e;
	k_sleep(K_USEC(GRID_US));
}

/* The last part of a frame waits for the transfer of the one before, and starts its own */
static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
	(void)area;
	(void)px;
	if (lv_display_flush_is_last(disp)) {
		if (frame_hook)
			frame_hook();
		k_sleep(K_TIMEOUT_ABS_US(s_done));
		s_done =
			LV_MAX(s_done, k_ticks_to_us_floor64((uint64_t)k_uptime_ticks())) + SCAN_US;
	}
	lv_display_flush_ready(disp);
}

static void look(void)
{
	int radius = s_page.there && s_page.at.opacity ? s_page.at.radius : 0;

	s_frames++;
	s_peak = LV_MAX(s_peak, gui_surface_bytes());
	if (!on_top("launcher"))
		return;
	if (launcher_viewport().zoom >= SHOWS_AT) {
		s_page.due++;
		s_page.missing += !radius;
	}
	/* The icon is there until the page is */
	s_page.jump = LV_MAX(s_page.jump, radius - LV_MAX(s_page.radius, 40));
	s_page.radius = radius;
}

/* The gui's own loop for so long, which sleeps as gui_run() does */
static void go(uint32_t ms)
{
	uint32_t from = osal_time_ms(), gone;

	while ((gone = osal_time_ms() - from) < ms) {
		uint32_t idle = gui_step();

		osal_sleep_ms(LV_CLAMP(1, idle, LV_MIN(10, ms - gone)));
	}
}

static void key(void)
{
	wm_crown_key(true);
	CHECK(wm_input(&s_press));
	go(60);
	wm_crown_key(false);
}

/* So many phases of the crown, one after each gap, with the contact bouncing now and then */
static void turn(const uint8_t gaps[4], unsigned phases)
{
	for (unsigned i = 0; i < phases; i++) {
		struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
				       .steps = i % 4 == 3,
				       .phases = 1 };

		(void)wm_input(&ev);
		if (i % 5 == 4) {
			ev.steps = 0;
			ev.phases = -1;
			(void)wm_input(&ev);
			ev.phases = 1;
			(void)wm_input(&ev);
		}
		go(gaps[i % 4]);
	}
}

static void open_menu(uint32_t rest)
{
	CHECK(on_top("root"));
	key();
	CHECK(on_top("launcher"));
	go(rest);
}

/* As many phases as open an icon on the watch, and three more */
#define PHASES 22
/* However many frames the picture is late */
#define ANY UINT_MAX

/*
 * A turn from the grid as it is, up to the page it opens: there it is in front, and it has grown
 * out of the icon without a jump. Its picture was there before that, so that nothing is told of a
 * late one, and no more than so many frames that were to show it did not
 */
static void opens(const char *what, const uint8_t gaps[4], unsigned late, const char *layer,
		  unsigned line)
{
	int before = test_failures, told;
	unsigned rows = s_rows;

	memset(&s_page, 0, sizeof(s_page));
	test_log_watch("opens without its picture");
	turn(gaps, PHASES);
	for (int i = 0; i < 300 && (launcher_animating() || !on_top(layer)); i++)
		go(10);
	told = test_log_hits;
	test_log_watch(NULL);
	go(100);
	CHECK(on_top(layer));
	CHECK_EQ(s_page.pictures, 1);
	CHECK_EQ(s_page.bad, 0);
	CHECK(s_page.due > 0);
	CHECK(s_page.jump <= JUMP);
	CHECK(s_page.missing <= late);
	CHECK(!told || late == ANY);
	printf("  %s, %u ms a phase: picture at zoom %d, %u rows drawn, %u of %u frames without "
	       "it, grew by %d px at most%s\n",
	       what, gaps[0], s_page.zoom, s_rows - rows, s_page.missing, s_page.due, s_page.jump,
	       told ? ", told late" : "");
	if (test_failures != before)
		printf("  in the turn at line %u\n", line);
}

static const uint8_t s_fast[] = { 12, 9, 15, 12 }, s_quick[] = { 24, 19, 28, 25 },
		     s_even[] = { 38, 30, 41, 35 }, s_slow[] = { 62, 71, 80, 66 },
		     s_slower[] = { 118, 130, 109, 121 };

/* The menu open and at rest: nothing runs, nothing is drawn, not even as the face goes on */
static void rests(void)
{
	unsigned rows, frames, busy = 0;

	open_menu(1500);
	rows = s_rows;
	frames = s_frames;
	go(3200);
	CHECK_EQ(s_rows, rows);
	CHECK_EQ(s_frames, frames);
	for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t))
		busy += !lv_timer_get_paused(t) && t->period < 250;
	CHECK_EQ(busy, 0);
	key();
	go(600);
	CHECK(on_top("root"));
}

static void publish_time(uint8_t hour, uint8_t minute)
{
	struct dc_time_clock t = { .year = 2026,
				   .month = 12,
				   .day = 23,
				   .weekday = 3,
				   .hour = hour,
				   .minute = minute,
				   .minute_uptime_ms = osal_time_ms() };

	CHECK_EQ(dc_publish(&dc_time_clock, &t, sizeof(t)), DC_OK);
}

static void publish_battery(uint8_t percent)
{
	struct dc_power_battery b = { .percent = percent };

	CHECK_EQ(dc_publish(&dc_power_battery, &b, sizeof(b)), DC_OK);
}

/* What changes on the face under the menu, which LVGL tells nobody of */
enum change {
	MINUTE,
	BATTERY,
	LANGUAGE,
	ANOTHER_FACE,
	CHANGES
};

/* As the picker does, which has read the face already */
static void put_on(const char *face)
{
	char path[40];

	lv_snprintf(path, sizeof(path), "S:faces/%s/face.xml", face);
	for (int i = 0; i < 100 && gui_preload(s_strip, path) == GUI_LOADING; i++)
		go(2);
	CHECK_EQ(gui_face_put_on(face), 0);
	gui_preload_release(s_strip);
}

static void change(enum change what)
{
	static uint8_t n;

	n++;
	switch (what) {
	case MINUTE:
		publish_time(10, n);
		break;
	case BATTERY:
		publish_battery(90 - 7 * n);
		break;
	case LANGUAGE:
		publish_language(n % 2 ? "zh" : "en");
		break;
	default:
		put_on(n % 2 ? "other" : "tturn");
		break;
	}
}

/* The picture is never an old one, whenever the face changes: with the menu at rest, right before
 * the turn, as it opens and before it does */
static void changes(void)
{
	static const struct {
		uint32_t before, open, rest;
	} when[] = { { 1500, 1500, 700 }, { 1500, 1500, 0 }, { 1500, 30, 150 }, { 0, 0, 0 } };

	s_like = root_host(0);
	for (int what = 0; what < CHANGES; what++) {
		/* A face is put on by its name once there is a list of them, in the language */
		for (int i = 0; i < 100 && gui_faces_load() < 0; i++)
			go(20);
		CHECK(gui_faces(NULL, 0) > 1);
		for (unsigned i = 0; i < DC_ARRAY_SIZE(when); i++) {
			go(when[i].before);
			if (!when[i].open)
				change(what);
			CHECK(on_top("root"));
			key();
			go(when[i].open);
			if (when[i].open)
				change(what);
			go(when[i].rest);
			/* All of another face is drawn under the turn */
			opens("changed", i % 2 ? s_slow : s_quick, what == ANOTHER_FACE ? 8 : 0,
			      "root", __LINE__);
		}
	}
	s_like = NULL;
	publish_language("en");
	go(1500);
}

/* The strip on by one place */
static void swipe_on(void)
{
	size_t from = root_index();

	swipe(360, 250, -300, 0, 6, 16, false);
	go(900);
	CHECK_EQ(root_index(), from + 1);
}

/* Where the icon of a slot is drawn now, for a grid at its normal size */
static struct honey_cell icon_of(unsigned slot)
{
	struct launcher_model model = { 0 };
	struct honey_cell c = { 0 };

	CHECK(launcher_model_open(&model, apps_catalog(), PANEL_W, PANEL_H));
	model.grid.x = launcher_viewport().x;
	model.grid.y = launcher_viewport().y;
	CHECK(honey_cell_at(&model.grid, slot, &c));
	launcher_model_close(&model);
	return c;
}

static void tap(unsigned slot)
{
	struct honey_cell c = icon_of(slot);

	finger(0, c.x, c.y, true);
	go(70);
	finger(0, c.x, c.y, false);
}

/* A tap on the icon of a slot, the grid at rest, opens that app; back again the grid has it in the
 * middle */
static void centre(unsigned slot)
{
	tap(slot);
	go(1500);
	CHECK(on_top("launched"));
	key();
	go(1500);
	CHECK(on_top("launcher"));
}

/* The launcher's catalog with no more icons than are seen whole, instead of the real one */
static bool s_few;

const struct apps_catalog *__real_apps_catalog(void);
const struct apps_catalog *__wrap_apps_catalog(void);

const struct apps_catalog *__wrap_apps_catalog(void)
{
	static const char *const names[] = { "hello0", "hello1", "tsurface", "hello3" };
	static const struct apps_desc *items[DC_ARRAY_SIZE(names)];
	static const struct apps_catalog few = { items, DC_ARRAY_SIZE(names) };

	if (!s_few)
		return __real_apps_catalog();
	for (size_t i = 0; i < few.count; i++) {
		items[i] = apps_find(__real_apps_catalog(), names[i]);
		CHECK(items[i] != NULL);
	}
	return &few;
}

static unsigned slot_of(const char *name)
{
	const struct apps_catalog *c = apps_catalog();
	unsigned slot = 1;

	for (size_t i = 0; i < c->count; i++) {
		if (!strcmp(c->items[i]->name, name))
			return slot;
		slot += !(c->items[i]->flags & APP_HIDDEN);
	}
	CHECK(false);
	return 0;
}

/* The grid is at rest with that icon in the middle, and nothing moves it any more */
static void rests_with(unsigned slot, unsigned line)
{
	int before = test_failures;
	struct launcher_view is = launcher_viewport();

	CHECK(on_top("launcher"));
	CHECK_EQ(is.zoom, HONEY_NORMAL_ZOOM);
	CHECK(!is.preview && is.reveal < 0);
	CHECK_EQ(icon_of(slot).x, PANEL_W / 2);
	CHECK_EQ(icon_of(slot).y, PANEL_H / 2);
	for (int i = 0; i < 60; i++) {
		struct launcher_view now;

		go(10);
		now = launcher_viewport();
		if (now.x != is.x || now.y != is.y || now.zoom != is.zoom) {
			CHECK(!"the grid moved");
			break;
		}
	}
	if (test_failures != before)
		printf("  with slot %u, line %u\n", slot, line);
}

/* A page on its way into its icon: its circle in the frames, from one to the next ever smaller */
static struct {
	unsigned frames, grew, aside;
	int radius;
} s_closing;

static void follow_page(void)
{
	const lv_area_t *at = &s_page.at.bounds;

	look();
	if (!s_page.there || !s_page.at.opacity)
		return;
	s_closing.frames++;
	s_closing.grew += s_closing.radius && s_page.at.radius > s_closing.radius;
	s_closing.radius = s_page.at.radius;
	/* About the middle of the screen, where its icon is from the first frame to the last */
	s_closing.aside += LV_ABS(at->x1 + at->x2 + 1 - PANEL_W) > 2 ||
			   LV_ABS(at->y1 + at->y2 + 1 - PANEL_H) > 2;
}

/* The crown leaves for the grid, whose icon the page ends on is in the middle from then on */
static void leave(unsigned slot, unsigned line)
{
	int before = test_failures;

	CHECK(on_top("launched"));
	memset(&s_closing, 0, sizeof(s_closing));
	frame_hook = follow_page;
	key();
	for (int i = 0; i < 100 && launcher_animating(); i++)
		go(5);
	frame_hook = look;
	CHECK(s_closing.frames > 1);
	CHECK_EQ(s_closing.grew, 0);
	CHECK_EQ(s_closing.aside, 0);
	if (test_failures != before)
		printf("  slot %u closing, line %u\n", slot, line);
	rests_with(slot, line);
}

/* The crown takes a launch back as its page grows out of the icon */
static void take_back(unsigned slot, unsigned line)
{
	for (int i = 0; i < 100 && !(s_page.there && s_page.at.opacity > 100); i++)
		go(5);
	CHECK(s_page.there && on_top("launcher"));
	key();
	go(1500);
	rests_with(slot, line);
}

/* A finger pulls a grid that is seen whole, and lets go */
static void pull(unsigned slot, unsigned line)
{
	int x = launcher_viewport().x;

	swipe(300, 420, -60, -10, 4, 20, false);
	CHECK(launcher_viewport().x < x);
	go(1500);
	rests_with(slot, line);
}

static int no_page(const char *path)
{
	return strncmp(path, "S:apps/hello1/", 14) ? 1 : -1;
}

/* An application that something over the screen opens, which may come to nothing */
static int launch_unseen(const char *name)
{
	int rc = 0;

	for (int i = 0; i < 300 && !(rc = nav_menu_launch(name)); i++)
		go(5);
	go(300);
	return rc;
}

/* Where the grid rests: with the icon in the middle that it was left for last, whatever became of
 * that, and with the face's as it opens from the face */
static void rests_where_left(bool few)
{
	unsigned hello0, hello1, hello3;

	s_few = few;
	/* The picture kept of the closed menu is one of the other catalog */
	launcher_reclaim();
	hello0 = slot_of("hello0");
	hello1 = slot_of("hello1");
	hello3 = slot_of("hello3");
	open_menu(1500);
	rests_with(0, __LINE__);

	/* From the rim, from the middle, and another one after it */
	tap(hello0);
	go(1500);
	leave(hello0, __LINE__);
	tap(hello0);
	go(1500);
	leave(hello0, __LINE__);
	tap(hello1);
	go(1500);
	leave(hello1, __LINE__);

	/* Taken back by the crown as its page grows: that had its icon in the middle too. And as
	 * the icon still slides there: back to where it was */
	tap(hello0);
	take_back(hello0, __LINE__);
	tap(hello1);
	go(40);
	CHECK(launcher_animating() && !(s_page.there && s_page.at.opacity));
	key();
	go(1500);
	rests_with(hello0, __LINE__);

	/* A page that cannot be built opens nothing. A grid that is panned stays where the slide
	 * has taken it */
	page_step_hook = no_page;
	tap(hello1);
	go(1500);
	rests_with(few ? hello0 : hello1, __LINE__);

	/* Opened by what covers the screen, as from its icon; and one of these that comes to
	 * nothing leaves the grid as it was, for a finger too: it cannot be built, or refuses to
	 * enter */
	CHECK_EQ(launch_unseen("hello3"), 1);
	leave(hello3, __LINE__);
	CHECK_EQ(launch_unseen("hello1"), -1);
	rests_with(hello3, __LINE__);
	page_step_hook = NULL;
	test_surface_answer = -1;
	CHECK_EQ(launch_unseen("tsurface"), -1);
	test_surface_answer = 0;
	rests_with(hello3, __LINE__);
	if (few)
		pull(hello3, __LINE__);

	/* One press: to the face's icon, and the face, which is taken back as any other. The next
	 * one opens the menu there */
	key();
	take_back(0, __LINE__);
	tap(hello0);
	go(1500);
	leave(hello0, __LINE__);

	/* So is the menu as it goes off the face, which it does without a picture of that */
	s_no_picture = true;
	key();
	for (int i = 0; i < 100 && launcher_viewport().reveal < 0; i++)
		go(5);
	CHECK(launcher_viewport().reveal >= 0);
	key();
	go(1500);
	s_no_picture = false;
	rests_with(0, __LINE__);
	if (few)
		pull(0, __LINE__);
	tap(hello0);
	go(1500);
	leave(hello0, __LINE__);
	key();
	go(1500);
	CHECK(on_top("root"));
	open_menu(1500);
	rests_with(0, __LINE__);
	key();
	go(1500);
	CHECK(on_top("root"));
	s_few = false;
	launcher_reclaim();
}

void test_launcher_turn(void)
{
	static const uint16_t soon[] = { 45, 100, 200, 300 };
	lv_display_t *disp = lv_display_get_default();
	uint8_t *room;

	lv_display_set_resolution(disp, PANEL_W, PANEL_H);
	s_fresh = osal_malloc(PANEL_W * PANEL_H * 2 + LV_DRAW_BUF_ALIGN);
	CHECK(s_fresh != NULL);
	if (!s_fresh)
		return;
	room = s_fresh;
	s_fresh = (uint8_t *)lv_draw_buf_align(room, LV_COLOR_FORMAT_RGB565);
	publish_time(10, 0);
	publish_battery(97);
	for (int i = 0, rc = WM_STARTING; i < 1000 && rc == WM_STARTING; i++) {
		go(5);
		rc = wm_start(s_strip, DC_ARRAY_SIZE(s_strip));
		CHECK(rc == WM_STARTING || rc == WM_STARTED);
	}
	go(2000);
	CHECK(root_host(0) != NULL);
	lv_display_set_flush_cb(disp, flush);
	lv_display_add_event_cb(disp, draw_frame, LV_EVENT_RENDER_START, NULL);
	frame_hook = look;

	/* From a rested grid, however fast */
	{
		const uint8_t *const paces[] = { s_fast, s_quick, s_even, s_slow, s_slower };

		for (unsigned i = 0; i < DC_ARRAY_SIZE(paces); i++) {
			open_menu(1500);
			opens("rested", paces[i], 0, "root", __LINE__);
			go(1000);
		}
	}
	/* However soon after the press, the menu still opening or just there */
	for (unsigned i = 0; i < DC_ARRAY_SIZE(soon); i++) {
		open_menu(soon[i]);
		opens("just opened", s_quick, i ? 0 : 2, "root", __LINE__);
		go(1000);
	}
	rests();
	go(1000);
	changes();

	/* A page the strip has: hello0's, beside the face. The app's launch before has given the
	 * picture back */
	open_menu(1500);
	centre(1);
	s_like = root_host(1);
	opens("resident app", s_slow, 0, "launched", __LINE__);
	key();
	go(1500);
	opens("resident app", s_quick, 0, "launched", __LINE__);
	key();
	go(1500);
	s_like = NULL;
	/* And one it has not, hello2's, which is read and built under the zoom */
	centre(3);
	CHECK(root_host(3) == NULL);
	opens("app not there", s_slow, 30, "launched", __LINE__);
	key();
	go(1500);
	opens("app not there", s_fast, ANY, "launched", __LINE__);
	key();
	go(1500);
	/* One press, and the grid goes back to the face's icon and that opens */
	key();
	go(1500);
	CHECK(on_top("root"));
	launcher_reclaim();
	go(1000);
	rests_where_left(false);
	rests_where_left(true);
	go(1000);

	/* The face, where the strip has moved on: another one is built for the picture */
	for (unsigned i = 0; i < 2; i++) {
		swipe_on();
		swipe_on();
		CHECK(root_host(0) == NULL);
		open_menu(1500);
		opens("face not there", i ? s_fast : s_slow, i ? ANY : 0, "root", __LINE__);
		CHECK_EQ(root_index(), 0);
		go(1000);
	}
	printf("  at most %u bytes of pictures, of %u\n", (unsigned)s_peak,
	       CONFIG_JANUS_COMPOSITOR_KB * 1024u);
	CHECK(s_peak <= CONFIG_JANUS_COMPOSITOR_KB * 1024u);
	frame_hook = NULL;
	osal_free(room);
}
