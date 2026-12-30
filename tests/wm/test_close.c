// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: a page closed by a control's close="true", by pm_back() and by pm_close(), and what the
 * surface is told of each page closed, whatever closes it. The surface tsurface's page under, built
 * and shown as the page a stack starts from, opens detail, and detail deeper. Every slide is seen
 * through the linker (CMakeLists.txt): tr_start() notes what it was asked, and how many of the
 * surface's actions the test had taken by then, its own executor run first, then starts the slide
 * as asked, unless the test has it refused. A close slides as the edge swipe does, after the
 * control's actions are published; one on under, above no page, does nothing and is logged once per
 * page. The surface is told once per page, with the page gone.
 */
#include "harness.h"

#include "datacenter/datacenter.h"
#include "gui/gui.h"
#include "gui/transition.h"
#include "runtime/abi.h"
#include "wm/launcher.h"
#include "wm/layer.h"
#include "wm/page_manager.h"

#include <string.h>

/* An animation can finish on the next LVGL tick. Tests drive it every 5 ms. */
#define SLIDE_MARGIN_MS (LV_DEF_REFR_PERIOD + 5)
#define DETAIL		"S:system/tsurface/detail.xml"

/* The surface's actions as the test takes them, on an executor of its own that it runs */
static dc_exec_t s_ex;
static struct {
	unsigned int n;
	char last[16];
	char data[16];
} s_events;

/* The last slide asked for, and how many were */
static struct {
	int n;
	lv_obj_t *in, *out;
	enum tr_from from;
	unsigned int flags;
	unsigned int events;
} s_slide;
/* Whether tr_start() starts no slide, as with none of its instances free */
static bool s_no_slide;

/* The surface's controller, on the gui's executor: wait is its cue to close its page */
static struct {
	int asked;
	int rc;
} s_back;

struct tr_run *__real_tr_start(lv_obj_t *in, lv_obj_t *out, enum tr_from from, unsigned int flags,
			       void (*done)(void *user, bool completed), void *user);
struct tr_run *__wrap_tr_start(lv_obj_t *in, lv_obj_t *out, enum tr_from from, unsigned int flags,
			       void (*done)(void *user, bool completed), void *user);

struct tr_run *__wrap_tr_start(lv_obj_t *in, lv_obj_t *out, enum tr_from from, unsigned int flags,
			       void (*done)(void *user, bool completed), void *user)
{
	if (s_ex != NULL)
		dc_exec_run(s_ex);
	s_slide.n++;
	s_slide.in = in;
	s_slide.out = out;
	s_slide.from = from;
	s_slide.flags = flags;
	s_slide.events = s_events.n;
	if (s_no_slide)
		return NULL;
	return __real_tr_start(in, out, from, flags, done, user);
}

static void on_event(const struct dc_topic *t, const void *data, void *user)
{
	const struct rtm_event *ev = data;

	(void)t;
	(void)user;
	s_events.n++;
	strncpy(s_events.last, ev->callback, sizeof(s_events.last) - 1);
	strncpy(s_events.data, ev->user_data, sizeof(s_events.data) - 1);
}

static void controller(const struct dc_topic *t, const void *data, void *user)
{
	const struct rtm_event *ev = data;

	(void)t;
	(void)user;
	if (strcmp(ev->callback, "wait") == 0) {
		s_back.asked++;
		s_back.rc = pm_back();
	}
}

/* The runner runs the test's executor itself */
static void kick(void *user)
{
	(void)user;
}

struct label_find {
	const char *text;
	lv_obj_t *found;
};

static lv_obj_tree_walk_res_t find_cb(lv_obj_t *obj, void *user)
{
	struct label_find *f = user;

	if (lv_obj_check_type(obj, &lv_label_class) &&
	    strcmp(lv_label_get_text(obj), f->text) == 0) {
		f->found = obj;
		return LV_OBJ_TREE_WALK_END;
	}
	return LV_OBJ_TREE_WALK_NEXT;
}

/* The label with this text on the screen, shown or not, or NULL */
static lv_obj_t *label(const char *text)
{
	struct label_find f = { text, NULL };

	lv_obj_tree_walk(lv_screen_active(), find_cb, &f);
	return f.found;
}

/* The box of the page the label with this text is on, the page manager's, or NULL */
static lv_obj_t *host(const char *text, lv_obj_t *base)
{
	lv_obj_t *stage = lv_obj_get_parent(base);
	lv_obj_t *obj = label(text);

	while (obj != NULL && lv_obj_get_parent(obj) != stage)
		obj = lv_obj_get_parent(obj);
	return obj;
}

/* Whether the label with this text is there and shown: it and all its parents */
static bool shown(const char *text)
{
	lv_obj_t *obj = label(text);

	if (obj == NULL)
		return false;
	for (; obj != NULL; obj = lv_obj_get_parent(obj)) {
		if (lv_obj_is_hidden(obj))
			return false;
	}
	return true;
}

/* The control of this name on the page the label with text is on */
static lv_obj_t *control(const char *text, const char *name)
{
	lv_obj_t *obj = label(text);
	lv_obj_t *c = NULL;

	while (obj != NULL && c == NULL) {
		obj = lv_obj_get_parent(obj);
		c = obj != NULL ? lv_obj_find_by_name(obj, name) : NULL;
	}
	CHECK(c != NULL);
	return c;
}

/* A click on it, as LVGL sends one when a finger lets go */
static void tap(const char *text, const char *name)
{
	lv_obj_t *c = control(text, name);

	if (c != NULL)
		lv_obj_send_event(c, LV_EVENT_CLICKED, NULL);
}

void test_open(const char *text, const char *name, size_t depth)
{
	tap(text, name);
	for (int i = 0; i < 100 && pm_open_pending(); i++)
		run_for(5);
	CHECK(!pm_open_pending());
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), depth);
	CHECK(layer_top() != NULL && strcmp(layer_top()->name, "app") == 0);
}

static void forget(void)
{
	memset(&s_slide, 0, sizeof(s_slide));
}

/* The last slide was a close's: the page in from the left, by itself, not dragged, and not live */
static void closing(lv_obj_t *in, lv_obj_t *out, unsigned int line)
{
	if (s_slide.n != 1 || s_slide.in != in || s_slide.out != out ||
	    s_slide.from != TR_FROM_LEFT || s_slide.flags != 0) {
		printf("  FAIL %s:%u: %d slide(s), in %p out %p from %d flags %u; expected 1, %p, "
		       "%p, %d, 0\n",
		       __FILE__, line, s_slide.n, (void *)s_slide.in, (void *)s_slide.out,
		       (int)s_slide.from, s_slide.flags, (void *)in, (void *)out,
		       (int)TR_FROM_LEFT);
		test_failures++;
	}
}

/* On a page above no other, close does nothing, its first logged, once per page built */
static void on_home(lv_obj_t *base)
{
	const char *const ignored = "pm: " TEST_SURFACE_UNDER ": close on a page above no other, "
				    "ignored";

	test_log_watch(ignored);
	forget();
	tap("under", "close");
	tap("under", "close");
	run_for(50);
	CHECK_EQ(test_log_hits, 1);
	CHECK_EQ(s_slide.n, 0);
	CHECK(!tr_busy());
	CHECK_EQ(pm_depth(), 0);
	CHECK(shown("under"));
	CHECK(!lv_obj_is_hidden(base));
	/* Nor does pm_back(), without a word */
	test_log_watch("pm: ");
	CHECK_EQ(pm_back(), -1);
	CHECK_EQ(test_log_hits, 0);
	CHECK_EQ(s_slide.n, 0);
	CHECK(test_surface_told(""));
}

/* done: its action published, then the slide back, the edge swipe's but by itself */
static void by_done(lv_obj_t *base)
{
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	lv_obj_t *done, *detail;
	lv_area_t at;
	unsigned int before;

	test_open("under", "open", 1);
	detail = host("detail", base);
	done = control("detail", "done");
	CHECK(detail != NULL && done != NULL);
	if (done == NULL)
		return;
	lv_obj_get_coords(done, &at);
	forget();
	test_log_watch("pm: close " DETAIL);
	before = s_events.n;
	/* A finger's tap, the click on its release */
	finger(0, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, true);
	finger(50, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, false);
	closing(base, detail, __LINE__);
	/* done was on the surface's topic before the slide was asked for */
	CHECK_EQ(s_slide.events, before + 1);
	CHECK(strcmp(s_events.last, "done") == 0);
	CHECK(strcmp(s_events.data, "detail") == 0);
	CHECK_EQ(test_log_hits, 1);
	CHECK(tr_busy());
	CHECK_EQ(pm_depth(), 1);
	/* One slide at a time: another close, or pm_back(), while it goes, asks for none */
	tap("detail", "done");
	CHECK_EQ(pm_back(), -1);
	CHECK_EQ(s_slide.n, 1);
	CHECK_EQ(test_log_hits, 1);
	/* The page is still there: the surface hears of it once it is gone */
	CHECK(test_surface_told(""));
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK(!tr_busy());
	CHECK(test_surface_told("detail:0"));
	CHECK_EQ(pm_depth(), 0);
	CHECK(label("detail") == NULL);
	CHECK(shown("under"));
	CHECK(layer_top() != NULL && strcmp(layer_top()->name, "app") != 0);

	/* The edge swipe's slide: the same pages, the same way, dragged. Let go a quarter of the
	 * way it springs back, and the surface is told nothing */
	test_open("under", "open", 1);
	detail = host("detail", base);
	forget();
	swipe(5, 120, w / 4, 0, 8, 50, false);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(s_slide.n, 1);
	CHECK(!tr_busy());
	CHECK_EQ(pm_depth(), 1);
	CHECK(shown("detail"));
	CHECK(test_surface_told(""));
	forget();
	swipe(5, 120, w / 2, 0, 8, 50, false);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(s_slide.n, 1);
	CHECK(s_slide.in == base && s_slide.out == detail);
	CHECK_EQ(s_slide.from, TR_FROM_LEFT);
	CHECK_EQ(s_slide.flags, TR_DRAG);
	CHECK_EQ(pm_depth(), 0);
	CHECK(test_surface_told("detail:0"));
}

/* A Row and a NavigationRow close the page as a Button does, with no action to publish */
static void by_rows(lv_obj_t *base)
{
	static const char *const rows[] = { "row", "nav" };

	for (size_t i = 0; i < DC_ARRAY_SIZE(rows); i++) {
		lv_obj_t *detail;
		unsigned int before;

		test_open("under", "open", 1);
		detail = host("detail", base);
		forget();
		before = s_events.n;
		tap("detail", rows[i]);
		closing(base, detail, __LINE__);
		CHECK_EQ(s_slide.events, before);
		run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
		CHECK_EQ(pm_depth(), 0);
		CHECK(shown("under"));
		CHECK(test_surface_told("detail:0"));
	}
}

/* Two deep: deeper closes back to detail; detail's own, under deeper, does nothing */
static void two_deep(lv_obj_t *base)
{
	lv_obj_t *detail;

	test_open("under", "open", 1);
	test_open("detail", "deeper", 2);
	detail = host("detail", base);
	forget();
	test_log_watch("close on a page above no other");
	tap("detail", "nav");
	run_for(50);
	CHECK_EQ(s_slide.n, 0);
	CHECK_EQ(test_log_hits, 0);
	CHECK_EQ(pm_depth(), 2);
	tap("deeper", "close");
	closing(detail, host("deeper", base), __LINE__);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), 1);
	CHECK(test_surface_told("deeper:1"));
	CHECK(shown("detail"));
	CHECK(label("deeper") == NULL);
	CHECK(layer_top() != NULL && strcmp(layer_top()->name, "app") == 0);
	tap("detail", "nav");
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), 0);
	CHECK(test_surface_told("detail:0"));
}

/* The surface's controller closes its page on wait, through pm_back(), as close does */
static void by_controller(lv_obj_t *base)
{
	lv_obj_t *detail;

	test_open("under", "open", 1);
	detail = host("detail", base);
	forget();
	memset(&s_back, 0, sizeof(s_back));
	s_back.rc = 1;
	test_log_watch("pm: close " DETAIL);
	tap("detail", "wait");
	CHECK_EQ(s_slide.n, 0);
	/* The controller takes it on the gui's executor, in a turn of the gui */
	for (int i = 0; i < 100 && !s_back.asked; i++)
		run_for(5);
	CHECK_EQ(s_back.asked, 1);
	CHECK_EQ(s_back.rc, 0);
	closing(base, detail, __LINE__);
	CHECK_EQ(test_log_hits, 1);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), 0);
	CHECK(shown("under"));
	CHECK(label("detail") == NULL);
	CHECK(test_surface_told("detail:0"));
}

/* No page left over the one a stack starts from, its opening given up, which the surface was told
 * once, and is not again */
static void gone(unsigned int line)
{
	bool told = test_surface_told("detail:0");

	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	if (!told || !test_surface_told("") || pm_open_pending() || tr_busy() || pm_depth() != 0 ||
	    label("detail") != NULL || !shown("under")) {
		printf("  FAIL %s:%u: the page is not gone, or not told once\n", __FILE__, line);
		test_failures++;
	}
}

/* detail opened from under until it slides in */
static void slide_in(void)
{
	tap("under", "open");
	for (int i = 0; i < 100 && pm_open_pending(); i++)
		run_for(5);
	CHECK(tr_busy());
	CHECK_EQ(pm_depth(), 0);
}

/* A page closed by its name, whatever it is at: at rest, still built, sliding in, on its way out
 * and dragged; and no other page, under it or not there */
static void by_name(lv_obj_t *base)
{
	int32_t width = lv_display_get_horizontal_resolution(lv_display_get_default());
	lv_obj_t *detail;

	CHECK_EQ(pm_close("detail"), -1);
	test_open("under", "open", 1);
	detail = host("detail", base);
	forget();
	test_log_watch("pm: close " DETAIL);
	CHECK_EQ(pm_close("deeper"), -1);
	CHECK_EQ(pm_close("under"), -1);
	CHECK_EQ(s_slide.n, 0);
	CHECK_EQ(pm_close("detail"), 0);
	CHECK_EQ(test_log_hits, 1);
	closing(base, detail, __LINE__);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	gone(__LINE__);

	/* Not the one under the page on top */
	test_open("under", "open", 1);
	test_open("detail", "deeper", 2);
	CHECK_EQ(pm_close("detail"), -1);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), 2);
	CHECK_EQ(pm_close("deeper"), 0);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK(test_surface_told("deeper:1"));
	CHECK_EQ(pm_close("detail"), 0);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	gone(__LINE__);

	/* Still being built, and no other then */
	tap("under", "open");
	CHECK(pm_open_pending());
	CHECK_EQ(pm_close("deeper"), -1);
	CHECK(pm_open_pending());
	CHECK_EQ(pm_close("detail"), 0);
	CHECK(!pm_open_pending());
	gone(__LINE__);
	/* Sliding in, it is there first, and then slides off as from rest */
	slide_in();
	forget();
	CHECK_EQ(pm_close("deeper"), -1);
	CHECK_EQ(pm_close("detail"), 0);
	CHECK_EQ(pm_depth(), 1);
	closing(base, host("detail", base), __LINE__);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	gone(__LINE__);
	/* On its way out, it is gone; and not a second time */
	test_open("under", "open", 1);
	CHECK_EQ(pm_back(), 0);
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 3);
	forget();
	CHECK_EQ(pm_close("detail"), 0);
	CHECK_EQ(pm_depth(), 0);
	CHECK_EQ(s_slide.n, 0);
	gone(__LINE__);
	CHECK_EQ(pm_close("detail"), -1);
	/* In the hand of a finger, which has nothing in it from then on */
	test_open("under", "open", 1);
	swipe(5, 120, width / 5, 0, 8, 50, true);
	CHECK_EQ(pm_close("detail"), 0);
	finger(50, 5 + width / 3, 120, true);
	finger(50, 5 + width / 3, 120, false);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	gone(__LINE__);
	test_log_watch(NULL);
}

/* A page given up before it has slid in, still read or built, or on its way */
static void given_up(void)
{
	static const struct layer modal = { .name = "test modal" };

	tap("under", "open");
	CHECK(pm_open_pending());
	CHECK(test_surface_told(""));
	pm_unwind();
	gone(__LINE__);

	/* A modal layer comes up as the page is built, then as it slides in */
	tap("under", "open");
	CHECK_EQ(layer_push_modal(&modal), 0);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	layer_remove(&modal);
	gone(__LINE__);
	slide_in();
	CHECK_EQ(layer_push_modal(&modal), 0);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	layer_remove(&modal);
	gone(__LINE__);

	/* The page is ready and cannot slide in */
	test_log_watch("cannot open page detail: no slide to bring it in");
	s_no_slide = true;
	tap("under", "open");
	for (int i = 0; i < 100 && pm_open_pending(); i++)
		run_for(5);
	s_no_slide = false;
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
	gone(__LINE__);

	/* Closed as it slides in, by its own control and pm_back(), which leave it alone, and by a
	 * swipe, whose press has it in place first */
	slide_in();
	tap("detail", "nav");
	CHECK_EQ(pm_back(), -1);
	CHECK(test_surface_told(""));
	swipe(5, 120, lv_display_get_horizontal_resolution(lv_display_get_default()) / 2, 0, 8, 50,
	      false);
	CHECK(test_surface_told(""));
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	gone(__LINE__);
	/* And by everything over under going at once */
	slide_in();
	pm_unwind();
	gone(__LINE__);
}

/* A finger on open until detail is built, unseen: the page under it still at rest and in sight */
static void pressed_ready(int32_t x, int32_t y)
{
	forget();
	finger(0, x, y, true);
	for (int i = 0; i < 200 && label("detail") == NULL; i++)
		run_for(5);
	/* And its picture */
	run_for(100);
	CHECK(label("detail") != NULL && !shown("detail"));
	CHECK(shown("under"));
	CHECK(!pm_open_pending());
	CHECK_EQ(s_slide.n, 0);
}

/* The page that a finger is on open for is made ready as long as the finger may still tap, and
 * goes, unseen and untold, once it scrolls instead */
static void by_press(lv_obj_t *base)
{
	lv_obj_t *open = control("under", "open");
	lv_obj_t *page = lv_obj_get_parent(open);
	lv_area_t at;
	int32_t x, y;

	lv_obj_get_coords(open, &at);
	x = (at.x1 + at.x2) / 2;
	y = (at.y1 + at.y2) / 2;

	/* Let go: the slide starts at once */
	pressed_ready(x, y);
	finger(0, x, y, false);
	CHECK(pm_open_pending());
	for (int i = 0; i < 3 && s_slide.n == 0; i++)
		run_for(5);
	CHECK_EQ(s_slide.n, 1);
	CHECK(s_slide.in == host("detail", base));
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), 1);
	CHECK(test_surface_told(""));
	pm_unwind();
	CHECK(test_surface_told("detail:0"));

	/* Let go before it is ready: opened as soon as it is, once */
	forget();
	finger(0, x, y, true);
	finger(0, x, y, false);
	CHECK(pm_open_pending());
	for (int i = 0; i < 200 && pm_open_pending(); i++)
		run_for(5);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(s_slide.n, 1);
	CHECK_EQ(pm_depth(), 1);
	pm_unwind();
	CHECK(test_surface_told("detail:0"));

	/* A finger that scrolls: the ready page goes as it lifts, one not ready yet at the next
	 * step, the finger still down */
	lv_obj_set_scrollable(page, true);
	lv_obj_set_style_pad_bottom(page, 300, 0);
	for (int ready = 1; ready >= 0; ready--) {
		if (ready)
			pressed_ready(x, y);
		else
			finger(0, x, y, true);
		finger(5, x, y - 30, true);
		if (!ready) {
			run_for(200);
			CHECK(label("detail") == NULL);
		}
		finger(5, x, y - 30, false);
		CHECK(label("detail") == NULL);
		CHECK(!pm_open_pending());
		run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
		CHECK_EQ(s_slide.n, 0);
		CHECK_EQ(pm_depth(), 0);
		CHECK(test_surface_told(""));
		lv_obj_scroll_to_y(page, 0, LV_ANIM_OFF);
	}
	lv_obj_remove_local_style_prop(page, LV_STYLE_PAD_BOTTOM, 0);
	lv_obj_set_scrollable(page, false);

	/* A finger that moves across, which nothing scrolls and no one takes, off the control or
	 * not: the page is not opened either */
	for (int ready = 1; ready >= 0; ready--) {
		if (ready)
			pressed_ready(x, y);
		else
			finger(0, x, y, true);
		finger(5, x + CONFIG_JANUS_GESTURE_TAP_PX + 2, y, true);
		finger(5, x + CONFIG_JANUS_GESTURE_TAP_PX + 2, y, false);
		CHECK(label("detail") == NULL);
		CHECK(!pm_open_pending());
		run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
		CHECK_EQ(s_slide.n, 0);
		CHECK_EQ(pm_depth(), 0);
		CHECK(test_surface_told(""));
	}

	/* Everything goes under the finger */
	pressed_ready(x, y);
	pm_unwind();
	CHECK(label("detail") == NULL);
	finger(0, x, y, false);
	CHECK(test_surface_told(""));
	/* The click after it still asks for the page */
	pm_unwind();
	CHECK(test_surface_told("detail:0"));
}

/* Every page over under going at once: the top one first, a close of it under way or not, by
 * itself and as the launcher opens over them, on a crown press */
static void unwound(void)
{
	const struct wm_input press = { .kind = WM_INPUT_CROWN_PRESS };

	for (int closing_too = 0; closing_too < 2; closing_too++) {
		test_open("under", "open", 1);
		test_open("detail", "deeper", 2);
		if (closing_too)
			CHECK_EQ(pm_back(), 0);
		CHECK(test_surface_told(""));
		pm_unwind();
		CHECK(test_surface_told("deeper:1 detail:0"));
		CHECK_EQ(pm_depth(), 0);
	}
	test_open("under", "open", 1);
	test_open("detail", "deeper", 2);
	for (int presses = 0; presses < 2; presses++) {
		CHECK(wm_input(&press));
		for (int i = 0; i < 400 && launcher_animating(); i++)
			run_for(5);
		run_for(100);
		CHECK(layer_top() != NULL &&
		      strcmp(layer_top()->name, presses ? "root" : "launcher") == 0);
		CHECK(test_surface_told(presses ? "" : "deeper:1 detail:0"));
		CHECK_EQ(pm_depth(), 0);
	}
}

/* A surface that has no page_closed closes its pages all the same */
static void untold(void)
{
	const struct apps_system quiet = { .enter = test_surface_desc.system->enter,
					   .leave = test_surface_desc.system->leave };
	struct apps_desc desc = test_surface_desc;
	struct pm_page *base;

	desc.system = &quiet;
	base = pm_page_build(&desc, "under");
	CHECK(base != NULL);
	pm_page_show(base);
	test_open("under", "open", 1);
	CHECK_EQ(pm_back(), 0);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), 0);
	CHECK(test_surface_told(""));
	pm_page_drop(base);
}

void test_close(void)
{
	dc_sub_t sub = NULL, ctl = NULL;
	struct pm_page *base;

	memset(&s_events, 0, sizeof(s_events));
	s_ex = dc_exec_create(kick, NULL);
	if (s_ex != NULL)
		sub = dc_subscribe(&test_surface_ui, s_ex, on_event, NULL);
	ctl = dc_subscribe(&test_surface_ui, gui_dc_exec(), controller, NULL);
	CHECK(sub != NULL && ctl != NULL);
	base = pm_page_build(&test_surface_desc, "under");
	CHECK(base != NULL);
	if (base != NULL && sub != NULL && ctl != NULL) {
		pm_page_show(base);
		on_home(pm_page_host(base));
		/* Built again, the page is another: its first close is logged again */
		pm_page_drop(base);
		base = pm_page_build(&test_surface_desc, "under");
		CHECK(base != NULL);
	}
	if (base != NULL && sub != NULL && ctl != NULL) {
		pm_page_show(base);
		on_home(pm_page_host(base));
		by_done(pm_page_host(base));
		by_rows(pm_page_host(base));
		two_deep(pm_page_host(base));
		by_controller(pm_page_host(base));
		by_press(pm_page_host(base));
		by_name(pm_page_host(base));
		given_up();
		unwound();
		/* The page under one still being built goes, and that one first */
		tap("under", "open");
		CHECK(pm_open_pending());
	}
	pm_page_drop(base);
	CHECK(!pm_open_pending());
	CHECK(test_surface_told("detail:0"));
	untold();
	CHECK(label("under") == NULL);
	test_log_watch(NULL);
	if (ctl != NULL)
		dc_unsubscribe(ctl);
	if (sub != NULL)
		dc_unsubscribe(sub);
	if (s_ex != NULL)
		CHECK_EQ(dc_exec_delete(s_ex), 0);
	s_ex = NULL;
}
