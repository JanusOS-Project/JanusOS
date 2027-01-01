// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the page manager. hello0 opens its second page and goes back, by the finger; the
 * test app tpm opens its pages one over another until there are as many as there can be. Under
 * the page manager's layer is one of the test's that counts the drags it would take, and takes
 * none.
 */
#include "harness.h"

#include "apps/apps.h"
#include "gui/preload.h"
#include "gui/transition.h"
#include "wm/app_manager.h"
#include "wm/layer.h"
#include "wm/page_manager.h"

#include <string.h>

/* An animation can finish on the next LVGL tick. Tests drive it every 5 ms. */
#define SLIDE_MARGIN_MS (LV_DEF_REFR_PERIOD + 5)

static int s_below;

static struct tr_run *below(const struct gesture *g, void *user)
{
	(void)g;
	(void)user;
	s_below++;
	return NULL;
}

static const struct layer_rule s_below_rules[] = {
	{ GESTURE_LEFT, LAYER_ANY_EDGE, below, NULL, "below", false },
	{ GESTURE_RIGHT, LAYER_ANY_EDGE, below, NULL, "below", false },
};

static const struct layer s_below_layer = { .name = "below", .rules = s_below_rules, .nrules = 2 };

static const struct apps_page s_tpm_pages[] = {
	{ "p1", "S:test/tpm/p1.xml" },
	{ "p2", "S:test/tpm/p2.xml" },
	{ "p3", "S:test/tpm/p3.xml" },
	{ "p4", "S:test/tpm/p4.xml" },
};

/* An app with pages and nothing else: no code, no topics */
static const struct apps_desc s_tpm = {
	.name = "tpm",
	.pages = s_tpm_pages,
	.npages = 4,
};

/* The same but for the page its p1 calls next, whose file is nowhere */
static const struct apps_page s_gone_pages[] = {
	{ "p1", "S:test/tpm/p1.xml" },
	{ "p2", "S:test/tpm/gone.xml" },
};

static const struct apps_desc s_gone = {
	.name = "tgone",
	.pages = s_gone_pages,
	.npages = 2,
};

/* More requests for a file than the gui has slots for */
#define REQUESTS 32

struct label_find {
	const char *text;
	lv_obj_t *found;
};

static lv_obj_tree_walk_res_t find_cb(lv_obj_t *obj, void *user)
{
	struct label_find *f = user;

	if (lv_obj_check_type(obj, &lv_label_class) && strcmp(lv_label_get_text(obj), f->text) == 0)
		f->found = obj;
	return LV_OBJ_TREE_WALK_NEXT;
}

/* The label with this text on the screen, shown or not, or NULL */
static lv_obj_t *label(const char *text)
{
	struct label_find f = { text, NULL };

	lv_obj_tree_walk(lv_screen_active(), find_cb, &f);
	return f.found;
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

/* The button of this name, on the page the label with text is on */
static lv_obj_t *button_of(const char *text, const char *button)
{
	lv_obj_t *obj = label(text);
	lv_obj_t *b = NULL;

	while (obj != NULL && b == NULL) {
		obj = lv_obj_get_parent(obj);
		b = obj != NULL ? lv_obj_find_by_name(obj, button) : NULL;
	}
	CHECK(b != NULL);
	return b;
}

/* A click on it, without a finger */
static void request(const char *text, const char *button)
{
	lv_obj_t *b = button_of(text, button);

	if (b != NULL)
		lv_obj_send_event(b, LV_EVENT_CLICKED, NULL);
}

static void click(const char *text, const char *button)
{
	request(text, button);
	/* A push registers its intent immediately and starts sliding only
     * after the file worker, incremental build and layout complete. */
	for (int i = 0; i < 100 && pm_open_pending(); i++)
		run_for(5);
	CHECK(!pm_open_pending());
}

/*
 * Whether obj and all it is in, up to the screen, are not scrolled and have no scroll bar to draw,
 * with the layout up to date
 */
static bool still(lv_obj_t *obj)
{
	lv_area_t hor, ver;

	lv_obj_update_layout(lv_screen_active());
	for (; obj != NULL; obj = lv_obj_get_parent(obj)) {
		lv_obj_get_scrollbar_area(obj, &hor, &ver);
		if (lv_area_get_width(&hor) > 0 || lv_area_get_width(&ver) > 0 ||
		    lv_obj_get_scroll_x(obj) != 0 || lv_obj_get_scroll_y(obj) != 0)
			return false;
	}
	return true;
}

/* A drag to the right from the left edge, by part of the screen's width, let go slowly */
static void back(int32_t part)
{
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());

	swipe(5, 120, w / part, 0, 8, 50, false);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
}

static void check_hello(void)
{
	const struct apps_desc *h = am_desc(am_find("hello0"));
	struct pm_page *base, *p;

	CHECK(pm_page_build(NULL, "main") == NULL);
	CHECK(pm_page_build(h, NULL) == NULL);
	CHECK(pm_page_build(h, "third") == NULL);
	base = pm_page_build(h, "main");
	CHECK(base != NULL);
	if (base == NULL)
		return;
	CHECK(pm_page_build(h, "main") == NULL);
	CHECK(lv_obj_is_hidden(pm_page_host(base)));
	CHECK(pm_page_host(NULL) == NULL);
	pm_page_show(base);
	CHECK(shown("hello0"));
	/* What the app manager's test left it at */
	CHECK(shown("tapped 2"));

	/* The second page slides in, by itself; then the app's layer is on top */
	click("hello0", "next");
	CHECK(tr_busy());
	CHECK_EQ(pm_depth(), 0);
	/* Half way, each image part past an edge: nothing to scroll, all the same */
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 2);
	CHECK(tr_busy());
	CHECK(still(pm_page_host(base)));
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 2 + SLIDE_MARGIN_MS);
	CHECK(!tr_busy());
	CHECK(still(pm_page_host(base)));
	CHECK_EQ(pm_depth(), 1);
	CHECK(layer_top() != NULL && strcmp(layer_top()->name, "app") == 0);
	CHECK(shown("second page"));
	CHECK(lv_obj_is_hidden(pm_page_host(base)));

	/* Across, not from the edge, it is nobody's, not even the layer's below */
	swipe(120, 120, -60, 0, 4, 20, true);
	CHECK(!tr_busy());
	finger(20, 60, 120, false);
	swipe(120, 120, 60, 0, 4, 20, true);
	CHECK(!tr_busy());
	finger(20, 180, 120, false);
	CHECK_EQ(s_below, 0);
	CHECK_EQ(pm_depth(), 1);

	/* Back a quarter of the way, held, then let go: it springs back, nothing changed */
	swipe(5, 120, lv_display_get_horizontal_resolution(lv_display_get_default()) / 4, 0, 8, 50,
	      true);
	CHECK(tr_busy());
	CHECK(still(pm_page_host(base)));
	finger(50, 5 + lv_display_get_horizontal_resolution(lv_display_get_default()) / 4, 120,
	       false);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), 1);
	CHECK(layer_top() != NULL && strcmp(layer_top()->name, "app") == 0);
	CHECK(shown("second page"));

	/* Back half the way: the second page is gone, and so is the layer */
	back(2);
	CHECK_EQ(pm_depth(), 0);
	CHECK(layer_top() == &s_below_layer);
	CHECK(shown("tapped 2"));
	CHECK(label("second page") == NULL);
	/* Gone from the gui too, or it could not be built again */
	p = pm_page_build(h, "second");
	CHECK(p != NULL);
	pm_page_drop(p);
	p = pm_acquire(h, h->pages[0].path);
	CHECK(p == base);
	pm_page_drop(base);
	CHECK(shown("hello0"));
	pm_page_drop(p);
	CHECK(label("hello0") == NULL);
	CHECK_EQ(s_below, 0);
}

static void check_no_layer(void)
{
	static const struct layer occupied[CONFIG_JANUS_LAYER_MAX] = { 0 };
	struct pm_page *p = pm_page_build(&s_tpm, "p1");
	size_t room = CONFIG_JANUS_LAYER_MAX - layer_count();

	CHECK(p != NULL);
	pm_page_show(p);
	for (size_t i = 0; i < room; i++)
		CHECK_EQ(layer_push(&occupied[i]), 0);
	test_log_watch("pm: tpm: cannot open page p2: no room for its layer");
	click("p1", "next");
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
	CHECK_EQ(pm_depth(), 0);
	CHECK(shown("p1"));
	CHECK(!label("p2"));
	for (size_t i = 0; i < room; i++)
		layer_remove(&occupied[i]);
	CHECK(layer_top() == &s_below_layer);
	pm_page_drop(p);
}

#ifndef TEST_NO_TOUCH
/* A finger down on the button for as long as a page takes to be prepared, without a word of the
 * page manager's, then let go: a tap, whose page is to have failed with one line, this one */
static void tap_fails(const char *text, const char *button, const char *line)
{
	lv_obj_t *b = button_of(text, button);
	lv_area_t at;

	if (b == NULL)
		return;
	lv_obj_update_layout(b);
	lv_obj_get_coords(b, &at);
	test_log_watch("pm: ");
	finger(20, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, true);
	CHECK(lv_obj_has_state(b, LV_STATE_PRESSED));
	run_for(200);
	CHECK_EQ(test_log_hits, 0);
	test_log_watch(line);
	finger(20, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, false);
	run_for(200);
	CHECK(!pm_open_pending());
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
}
#endif

/*
 * A page that does not open is told of with its name and the reason, once for each time it is asked
 * for; that a finger's page could not be prepared is told by the click that asks for it
 */
static void check_told(void)
{
	static const char no_slot[] = "pm: tpm: cannot open page p2: no free staging slot";
	static const char no_file[] = "pm: tgone: cannot open page p2: resource unavailable";
	static const char owners[REQUESTS];
	struct pm_page *base = pm_page_build(&s_tpm, "p1");
	struct pm_page *p;
	int n = 0;

	CHECK(base != NULL);
	pm_page_show(base);
	/* Every slot for the files of a page is someone else's */
	while (n < REQUESTS && gui_preload(&owners[n], "S:test/tpm/p4.xml") != GUI_LOAD_FAILED)
		n++;
	CHECK(n > 0 && n < REQUESTS);
	run_for(200);
	test_log_watch(no_slot);
	click("p1", "next");
	CHECK_EQ(test_log_hits, 1);
#ifndef TEST_NO_TOUCH
	tap_fails("p1", "next", no_slot);
	tap_fails("p1", "other", "pm: tpm: cannot open page second: no such page");
#endif
	/* Whoever has a page built for a place of its own, not over another, is told the same */
	test_log_watch(no_slot);
	CHECK(pm_page_request(&s_tpm, "p2") == NULL);
	CHECK_EQ(test_log_hits, 1);
	while (n > 0)
		gui_preload_release(&owners[--n]);
	run_for(50);
	CHECK_EQ(pm_depth(), 0);

	/* And without a word it opens, now that there is room */
	test_log_watch("page p2");
	click("p1", "next");
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), 1);
	CHECK(shown("p2"));
	CHECK_EQ(test_log_hits, 0);
	pm_unwind();
	pm_page_drop(base);

	/* Its file cannot be read, which a later turn finds */
	base = pm_page_build(&s_gone, "p1");
	CHECK(base != NULL);
	pm_page_show(base);
	test_log_watch(no_file);
	click("p1", "next");
	CHECK_EQ(test_log_hits, 1);
	click("p1", "next");
	CHECK_EQ(test_log_hits, 2);
#ifndef TEST_NO_TOUCH
	tap_fails("p1", "next", no_file);
#endif
	CHECK_EQ(pm_depth(), 0);
	CHECK(shown("p1"));
	/* Its owner may go on to look at one that failed */
	test_log_watch(no_file);
	p = pm_page_request(&s_gone, "p2");
	CHECK(p != NULL);
	for (int i = 0; i < 100 && pm_page_continue(p) == 0; i++)
		run_for(5);
	CHECK_EQ(pm_page_continue(p), -1);
	CHECK_EQ(test_log_hits, 1);
	pm_page_drop(p);
	test_log_watch(NULL);
	pm_page_drop(base);
}

static void check_deep(void)
{
	struct pm_page *base = pm_page_build(&s_tpm, "p1");
	char name[4];

	CHECK(base != NULL);
	pm_page_show(base);

	/* Not a page of tpm's, whoever else has one of that name */
	test_log_watch("pm: tpm: cannot open page second: no such page");
	click("p1", "other");
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
	CHECK(!tr_busy());
	CHECK_EQ(pm_depth(), 0);

	/* A modal layer arriving during either build or motion stays on top. */
	for (int start = 0; start < 2; start++) {
		static const struct layer modal = { .name = "test modal" };
		test_log_watch("pm: tpm: page p2 does not open");
		if (start)
			click("p1", "next");
		else
			request("p1", "next");
		CHECK_EQ(layer_push_modal(&modal), 0);
		CHECK(layer_modal());
		run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
		CHECK(layer_top() == &modal);
		CHECK_EQ(pm_depth(), 0);
		CHECK_EQ(test_log_hits, 1);
		test_log_watch(NULL);
		CHECK(shown("p1"));
		request("p1", "next");
		CHECK(!pm_open_pending());
		layer_remove(&modal);
		CHECK(!layer_modal());
	}

	/* Start a press before the page has arrived, cross slop afterwards. */
	request("p1", "next");
	CHECK(pm_open_pending());
	finger(0, 5, 120, true);
	for (int i = 0; i < 100 && pm_open_pending(); i++)
		run_for(5);
	CHECK(tr_busy());
	finger(20, 120, 120, true);
	CHECK_EQ(pm_depth(), 1);
	finger(20, 210, 120, false);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), 0);
	CHECK(shown("p1"));

	/* Back before a push completes must target the page coming in,
     * even for the first push, where the app layer is not installed yet. */
	click("p1", "next");
	run_for(30);
	back(2);
	CHECK_EQ(pm_depth(), 0);
	CHECK(shown("p1"));
	if (CONFIG_JANUS_PM_DEPTH >= 2) {
		click("p1", "next");
		run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
		click("p2", "next");
		run_for(30);
		CHECK_EQ(pm_depth(), 1);
		back(2);
		CHECK_EQ(pm_depth(), 1);
		CHECK(shown("p2"));
		pm_unwind();
		CHECK_EQ(pm_depth(), 0);
		CHECK(shown("p1"));
	}
	for (int n = 1; n <= CONFIG_JANUS_PM_DEPTH; n++) {
		snprintf(name, sizeof(name), "p%d", n);
		click(name, "next");
		run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
		CHECK_EQ(pm_depth(), n);
	}
	/* As many as there can be: one more does not open */
	snprintf(name, sizeof(name), "p%d", CONFIG_JANUS_PM_DEPTH + 1);
	CHECK(shown(name));
	click(name, "next");
	CHECK(!tr_busy());
	CHECK_EQ(pm_depth(), CONFIG_JANUS_PM_DEPTH);

	/* Back one at a time; the layer goes with the last */
	for (int n = CONFIG_JANUS_PM_DEPTH; n > 0; n--) {
		CHECK(layer_top() != NULL && strcmp(layer_top()->name, "app") == 0);
		back(2);
		CHECK_EQ(pm_depth(), n - 1);
		snprintf(name, sizeof(name), "p%d", n);
		CHECK(shown(name));
	}
	CHECK(layer_top() == &s_below_layer);
	pm_page_drop(base);
}

/*
 * A system page: built hidden in a box of its own, made by its create() once, dropped with its
 * destroy(); one whose create() fails leaves nothing, not even what it made
 */
static void check_sys(void)
{
	static const struct pm_sys_page no_create = { .name = "none" };
	lv_obj_t *stage;
	uint32_t boxes;
	struct pm_page *p;

	test_sys_created = 0;
	test_sys_destroyed = 0;
	p = pm_sys_page_build(&test_sys_page);
	CHECK(p != NULL);
	if (p == NULL)
		return;
	CHECK_EQ(test_sys_created, 1);
	/* Where every page's box goes, this one's among them */
	stage = lv_obj_get_parent(pm_page_host(p));
	boxes = lv_obj_get_child_count(stage) - 1;
	CHECK(lv_obj_is_hidden(pm_page_host(p)));
	CHECK(label(TEST_SYS_TEXT) != NULL && !shown(TEST_SYS_TEXT));
	/* Built already: not again, and its create() is not called */
	CHECK(pm_sys_page_build(&test_sys_page) == NULL);
	CHECK_EQ(test_sys_created, 1);
	pm_page_show(p);
	CHECK(shown(TEST_SYS_TEXT));
	pm_page_drop(p);
	CHECK_EQ(test_sys_destroyed, 1);
	CHECK(label(TEST_SYS_TEXT) == NULL);
	CHECK_EQ(lv_obj_get_child_count(stage), boxes);

	CHECK(pm_sys_page_build(NULL) == NULL);
	CHECK(pm_sys_page_build(&no_create) == NULL);
	CHECK(pm_sys_page_build(&test_sys_broken) == NULL);
	CHECK(label(TEST_SYS_BROKEN_TEXT) == NULL);
	CHECK_EQ(lv_obj_get_child_count(stage), boxes);
}

void test_pm(void)
{
	CHECK_EQ(pm_init(), 0);
	CHECK_EQ(pm_init(), -1);
	CHECK_EQ(layer_push(&s_below_layer), 0);
	check_hello();
	check_no_layer();
	check_told();
	check_deep();
	check_sys();
	layer_remove(&s_below_layer);
	CHECK_EQ(pm_depth(), 0);
	CHECK_EQ(s_below, 0);
}
