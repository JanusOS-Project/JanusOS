// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: <page_open>. A click on the widget it is in hands the widget and the page's name
 * to the function registered with gui_on_page_open(); a page with a bad one does not load. And
 * close="true": a click on a Button, Row or NavigationRow with it hands the control to the
 * function registered with gui_on_page_close(), after the click's actions are published; a
 * control with close and page, or another element with close, fails its page at its line.
 */
#include "harness.h"

#include "gui/gui.h"
#include "loader/fonts.h"
#include "loader/source/ui.h"
#include "runtime/abi.h"

#include <string.h>

/* What the registered function was given last */
static struct {
	int n;
	lv_obj_t *from;
	char page[32];
} s_asked;

static void on_open(lv_obj_t *from, const char *page)
{
	s_asked.n++;
	s_asked.from = from;
	strncpy(s_asked.page, page, sizeof(s_asked.page) - 1);
}

static lv_obj_t *build(const char *file, struct gui_app_page *p, char *path, size_t size)
{
	lv_obj_t *view;

	snprintf(path, size, "S:test/xml/%s.xml", file);
	*p = (struct gui_app_page){ .path = path, .app = "tapp" };
	wait_ready(p, path);
	view = gui_page_create(lv_screen_active(), p);
	gui_preload_release(p);
	return view;
}

static void click(lv_obj_t *page, const char *name, lv_event_code_t code)
{
	lv_obj_t *obj = lv_obj_find_by_name(page, name);

	CHECK(obj != NULL);
	if (obj != NULL)
		lv_obj_send_event(obj, code, NULL);
}

void test_page_open(void)
{
	struct gui_app_page p;
	char path[48];
	lv_obj_t *page;

	memset(&s_asked, 0, sizeof(s_asked));
	page = build("po_ok", &p, path, sizeof(path));
	CHECK(page != NULL);
	if (page == NULL)
		return;
	/* Nobody registered: nothing happens */
	click(page, "next", LV_EVENT_CLICKED);

	gui_on_page_open(on_open);
	click(page, "next", LV_EVENT_PRESSED);
	click(page, "next", LV_EVENT_RELEASED);
	CHECK_EQ(s_asked.n, 0);
	click(page, "next", LV_EVENT_CLICKED);
	CHECK_EQ(s_asked.n, 1);
	CHECK(s_asked.from == lv_obj_find_by_name(page, "next"));
	CHECK(strcmp(s_asked.page, "second") == 0);
	memset(s_asked.page, 0, sizeof(s_asked.page));
	click(page, "far", LV_EVENT_CLICKED);
	CHECK_EQ(s_asked.n, 2);
	CHECK(s_asked.from == lv_obj_find_by_name(page, "far"));
	CHECK(strcmp(s_asked.page, "third") == 0);
	gui_page_delete(page, &p);

	page = build("po_longest", &p, path, sizeof(path));
	CHECK(page != NULL);
	click(page, "next", LV_EVENT_CLICKED);
	CHECK(strcmp(s_asked.page, "abcdefghijklmnopqrstuvw") == 0);
	gui_page_delete(page, &p);

	/* No page, an attribute it does not have, a name too long */
	CHECK(build("po_no_page", &p, path, sizeof(path)) == NULL);
	CHECK(build("po_attr", &p, path, sizeof(path)) == NULL);
	CHECK(build("po_long", &p, path, sizeof(path)) == NULL);
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 0);

	gui_on_page_open(NULL);
	/* Leave no idle face behind for the memory checks of the next groups */
	font_trim();
}

/* What the app's page published on tapp/ui, taken on the test's executor */
static struct {
	unsigned int n;
	char last[16];
} s_events;

static void on_event(const struct dc_topic *t, const void *data, void *user)
{
	const struct rtm_event *ev = data;

	(void)t;
	(void)user;
	s_events.n++;
	strncpy(s_events.last, ev->callback, sizeof(s_events.last) - 1);
}

/* The runner runs the executor itself */
static void kick(void *user)
{
	(void)user;
}

/* What the function gui_on_page_close() registered was given last, and how many events the
 * app had taken by then: the click's own ones are queued on the executor already, if they were
 * published before the close was asked for */
static dc_exec_t s_ex;
static struct {
	int n;
	lv_obj_t *from;
	unsigned int events;
} s_closed;

static void on_close(lv_obj_t *from)
{
	dc_exec_run(s_ex);
	s_closed.n++;
	s_closed.from = from;
	s_closed.events = s_events.n;
}

/* A page of the app tapp, whose actions go on tapp/ui */
static lv_obj_t *build_app(const char *file, struct gui_app_page *p, char *path, size_t size)
{
	lv_obj_t *view;

	snprintf(path, size, "S:test/xml/%s.xml", file);
	*p = (struct gui_app_page){ .path = path, .app = "tapp", .events = &tapp_ui };
	wait_ready(p, path);
	view = gui_page_create(lv_screen_active(), p);
	gui_preload_release(p);
	return view;
}

/* The page fails as the reader rejects it, with the reason and the line */
static void rejected(const char *file, enum ui_error error, uint32_t line)
{
	struct gui_app_page p;
	char path[48];
	uint32_t at = 0;

	snprintf(path, sizeof(path), "S:test/xml/%s.xml", file);
	p = (struct gui_app_page){ .path = path, .app = "tapp", .events = &tapp_ui };
	CHECK_EQ(wait_ready(&p, path), GUI_LOAD_FAILED);
	CHECK_STR(gui_preload_error(&p, &at) ? gui_preload_error(&p, &at) : "(none)",
		  ui_message(error));
	CHECK_EQ(at, line);
	gui_preload_release(&p);
}

/* The page's controls clicked, with the function registered or not */
static void clicks(lv_obj_t *page)
{
	lv_obj_t *button = lv_obj_find_by_name(page, "button");
	lv_obj_t *row = lv_obj_find_by_name(page, "row");
	lv_obj_t *nav = lv_obj_find_by_name(page, "nav");
	unsigned int before;

	/* Nobody registered: the click publishes its action and closes nothing */
	click(page, "button", LV_EVENT_CLICKED);
	dc_exec_run(s_ex);
	CHECK_EQ(s_events.n, 1);
	CHECK_EQ(s_closed.n, 0);

	/* A press or a release is no click */
	gui_on_page_close(on_close);
	click(page, "button", LV_EVENT_PRESSED);
	click(page, "button", LV_EVENT_RELEASED);
	CHECK_EQ(s_closed.n, 0);

	/* Each of the three kinds asks with itself, after the click's action is published */
	before = s_events.n;
	click(page, "button", LV_EVENT_CLICKED);
	CHECK_EQ(s_closed.n, 1);
	CHECK(s_closed.from == button);
	CHECK_EQ(s_closed.events, before + 1);
	CHECK_STR(s_events.last, "done");
	click(page, "row", LV_EVENT_CLICKED);
	CHECK_EQ(s_closed.n, 2);
	CHECK(s_closed.from == row);
	CHECK_EQ(s_closed.events, before + 2);
	CHECK_STR(s_events.last, "row");
	click(page, "nav", LV_EVENT_CLICKED);
	CHECK_EQ(s_closed.n, 3);
	CHECK(s_closed.from == nav);
	CHECK_EQ(s_closed.events, before + 2);
	/* A Row that closes takes clicks as one with an action does; one with neither does not */
	CHECK(row != NULL && lv_obj_is_clickable(row));
	CHECK(nav != NULL && lv_obj_is_clickable(nav));
	CHECK(!lv_obj_is_clickable(lv_obj_find_by_name(page, "plain")));

	/* close="false" and no close ask nothing */
	click(page, "stay", LV_EVENT_CLICKED);
	click(page, "plain", LV_EVENT_CLICKED);
	CHECK_EQ(s_closed.n, 3);
	dc_exec_run(s_ex);
	CHECK_STR(s_events.last, "stay");

	/* Dropped: a click closes nothing */
	gui_on_page_close(NULL);
	click(page, "button", LV_EVENT_CLICKED);
	CHECK_EQ(s_closed.n, 3);
}

void test_page_close(void)
{
	dc_sub_t sub;
	struct gui_app_page p;
	char path[48];
	lv_obj_t *page;

	memset(&s_closed, 0, sizeof(s_closed));
	memset(&s_events, 0, sizeof(s_events));
	s_ex = dc_exec_create(kick, NULL);
	sub = s_ex != NULL ? dc_subscribe(&tapp_ui, s_ex, on_event, NULL) : NULL;
	CHECK(sub != NULL);
	page = build_app("pc_ok", &p, path, sizeof(path));
	CHECK(page != NULL);
	if (sub != NULL && page != NULL)
		clicks(page);
	gui_on_page_close(NULL);
	gui_page_delete(page, &p);

	/* close with page on one control, and close on a Label, fail at the line of the control */
	rejected("pc_page", UI_CONFLICT, 10);
	rejected("pc_label", UI_ATTRIBUTE, 10);
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 0);

	if (sub != NULL)
		dc_unsubscribe(sub);
	if (s_ex != NULL)
		CHECK_EQ(dc_exec_delete(s_ex), 0);
	s_ex = NULL;
	/* Leave no idle face behind for the memory checks of the next groups */
	font_trim();
}
