// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the actions of an app's page name the app's own callbacks, registered nowhere
 * in C, and publish them on the app's event topic, tapp/ui, as their triggers fire. What an app
 * cannot have fails the page. The test takes the events on an executor of its own.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/preload.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "runtime/abi.h"

#include <string.h>

static const struct dc_topic *const s_topics[] = { &tapp_main };

static struct {
	struct rtm_event ev[8];
	unsigned int n;
} s_got;

static void on_event(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	if (s_got.n < DC_ARRAY_SIZE(s_got.ev))
		memcpy(&s_got.ev[s_got.n], data, sizeof(struct rtm_event));
	s_got.n++;
}

/* The runner runs the executor itself */
static void kick(void *user)
{
	(void)user;
}

/* The page built, which show() deletes before it builds another one */
static char s_path[48];
static struct gui_app_page s_page;
static lv_obj_t *s_obj;

static int show(const char *file, const struct dc_topic *events)
{
	gui_page_delete(s_obj, &s_page);
	snprintf(s_path, sizeof(s_path), "S:test/xml/%s.xml", file);
	s_page = (struct gui_app_page){
		.path = s_path,
		.app = "tapp",
		.topics = s_topics,
		.ntopics = 1,
		.events = events,
	};
	printf("  %s:\n", file);
	wait_ready(&s_page, s_path);
	s_obj = gui_page_create(lv_screen_active(), &s_page);
	gui_preload_release(&s_page);
	return s_obj != NULL ? 0 : -1;
}

/* Send a button an event, and return how many events the app got for it */
static unsigned int send(dc_exec_t ex, const char *button, lv_event_code_t code)
{
	lv_obj_t *obj = lv_obj_find_by_name(lv_screen_active(), button);
	unsigned int before = s_got.n;

	CHECK(obj != NULL);
	if (obj != NULL)
		lv_obj_send_event(obj, code, NULL);
	dc_exec_run(ex);
	return s_got.n - before;
}

static void check_got(unsigned int i, const char *callback, const char *data, uint32_t code)
{
	if (i >= s_got.n) {
		CHECK(i < s_got.n);
		return;
	}
	CHECK(strcmp(s_got.ev[i].callback, callback) == 0);
	CHECK(strcmp(s_got.ev[i].user_data, data) == 0);
	CHECK_EQ(s_got.ev[i].code, code);
}

static bool opened;

static void navigate(lv_obj_t *obj, const char *page)
{
	opened = obj && !strcmp(page, "other");
}

static void controls(dc_exec_t ex)
{
	struct gui_app_page page = {
		.path = "S:test/xml/controls.xml",
		.app = "tapp",
		.topics = s_topics,
		.ntopics = 1,
		.events = &tapp_ui,
	};
	lv_obj_t *screen = lv_screen_active();
	lv_obj_t *root = NULL;
	lv_obj_t *toggle, *picker, *label, *row;
	lv_subject_t *count;
	lv_mem_monitor_t before, after;
	enum gui_load status = GUI_LOADING;
	const char *leaf = "S:test/xml/caption.xml";
	int rc = 0;
	unsigned steps = 0;

	for (unsigned i = 0; i < 500 && status == GUI_LOADING; i++) {
		status = gui_preload(&leaf, leaf);
		osal_sleep_ms(2);
	}
	CHECK_EQ(status, GUI_READY);
	CHECK_EQ(loader_component("caption", leaf), 0);
	gui_preload_release(&leaf);
	status = GUI_LOADING;
	for (unsigned i = 0; i < 500 && status == GUI_LOADING; i++) {
		status = gui_preload(&page, page.path);
		osal_sleep_ms(2);
	}
	CHECK_EQ(status, GUI_READY);
	if (status != GUI_READY)
		goto done;

	/*
	 * A page half built and cancelled gives back all it took, measured on the second of two
	 * identical rounds: the first moves the display's event array, which its labels grow and
	 * shrink, into the block it keeps (see check_memory() in test_app_page.c).
	 */
	for (int pass = 0; pass < 2; pass++) {
		lv_mem_monitor(&before);
		/* The first resource and the first controls fit in different steps. */
		for (int i = 0; i < 4; i++)
			CHECK_EQ(gui_page_step(screen, &page, &root), 0);
		CHECK(!root);
		CHECK_EQ(lv_obj_get_child_count(screen), 1);
		if (lv_obj_get_child_count(screen))
			CHECK(lv_obj_is_hidden(lv_obj_get_child(screen, 0)));
		gui_page_cancel(&page);
		lv_mem_monitor(&after);
	}
	CHECK_EQ(after.total_size - after.free_size, before.total_size - before.free_size);
	CHECK_EQ(after.used_cnt, before.used_cnt);
	CHECK_EQ(lv_obj_get_child_count(screen), 0);
	CHECK_EQ(gui_page_step(screen, &page, &root), 0);
	loader_component_drop("caption");
	while (!rc && steps++ < 32)
		rc = gui_page_step(screen, &page, &root);
	CHECK_EQ(rc, 1);
	CHECK(steps > 4);
	if (!root)
		goto done;
	gui_preload_release(&page);
	CHECK(!lv_obj_is_hidden(root));
	label = lv_obj_find_by_name(root, "reused");
	CHECK(label != NULL);
	if (label)
		CHECK_STR(lv_label_get_text(label), "Reusable");
	picker = lv_obj_find_by_name(root, "pick");
	toggle = lv_obj_find_by_name(root, "switch");
	label = lv_obj_find_by_name(root, "prompt");
	row = lv_obj_find_by_name(root, "count");
	count = loader_subject_find(page.path, "main.count");
	CHECK(picker && toggle && label && row && count);
	if (!picker || !toggle || !label || !row || !count)
		goto done;
	lv_subject_set_int(count, 23);
	CHECK_STR(lv_label_get_text(lv_obj_find_by_name(row, "value")), "23");
	CHECK(lv_color_eq(lv_obj_get_style_text_color(label, 0), lv_color_hex(0x66dd00)));
	lv_subject_set_int(count, 2);
	CHECK_STR(lv_label_get_text(lv_obj_find_by_name(row, "value")), "02");
	CHECK(lv_color_eq(lv_obj_get_style_text_color(label, 0), lv_color_hex(0xfedcba)));
	gui_on_page_open(navigate);
	CHECK_EQ(send(ex, "go", LV_EVENT_CLICKED), 0);
	CHECK(opened);
	gui_on_page_open(NULL);
	CHECK_EQ(lv_roller_get_selected(picker), 1);
	lv_roller_set_selected(picker, 2, LV_ANIM_OFF);
	CHECK_EQ(send(ex, "pick", LV_EVENT_VALUE_CHANGED), 1);
	lv_obj_add_state(toggle, LV_STATE_CHECKED);
	CHECK_EQ(send(ex, "switch", LV_EVENT_VALUE_CHANGED), 1);
	CHECK_EQ(send(ex, "button", LV_EVENT_CLICKED), 1);
	check_got(4, "choose", "2", RTM_EVENT_VALUE_CHANGED);
	check_got(5, "mode", "1", RTM_EVENT_VALUE_CHANGED);
	check_got(6, "tap", "item", RTM_EVENT_CLICKED);
done:
	if (root)
		gui_page_delete(root, &page);
	else
		gui_page_cancel(&page);
	gui_preload_release(&page);
	CHECK_EQ(lv_obj_get_child_count(screen), 0);
}

void test_app_events(void)
{
	dc_exec_t ex = dc_exec_create(kick, NULL);
	dc_sub_t sub = dc_subscribe(&tapp_ui, ex, on_event, NULL);

	CHECK(ex != NULL && sub != NULL);
	if (ex == NULL || sub == NULL)
		return;
	CHECK_EQ(show("ev_ok", &tapp_ui), 0);

	/* Each fires on its own trigger only, sent in the order a press sends them */
	CHECK_EQ(send(ex, "tap", LV_EVENT_PRESSED), 0);
	CHECK_EQ(send(ex, "tap", LV_EVENT_RELEASED), 0);
	CHECK_EQ(send(ex, "tap", LV_EVENT_CLICKED), 1);
	CHECK_EQ(send(ex, "hold", LV_EVENT_PRESSED), 0);
	CHECK_EQ(send(ex, "hold", LV_EVENT_LONG_PRESSED), 1);
	CHECK_EQ(send(ex, "hold", LV_EVENT_RELEASED), 0);
	CHECK_EQ(send(ex, "hold", LV_EVENT_CLICKED), 0);
	CHECK_EQ(send(ex, "both", LV_EVENT_PRESSED), 1);
	CHECK_EQ(send(ex, "both", LV_EVENT_RELEASED), 1);
	CHECK_EQ(send(ex, "both", LV_EVENT_CLICKED), 0);
	CHECK_EQ(s_got.n, 4);
	check_got(0, "tap", "x", RTM_EVENT_CLICKED);
	check_got(1, "hold", "", RTM_EVENT_LONG_PRESSED);
	check_got(2, "down", "", RTM_EVENT_PRESSED);
	check_got(3, "up", "", RTM_EVENT_RELEASED);

	/* What an app cannot have */
	CHECK_EQ(show("ev_long_name", &tapp_ui), -1);
	CHECK_EQ(show("ev_long_data", &tapp_ui), -1);
	CHECK_EQ(show("ev_trigger", &tapp_ui), -1);
	CHECK_EQ(show("ev_no_name", &tapp_ui), -1);
	/* Events, but the app takes none; an event topic of another size */
	CHECK_EQ(show("ev_ok", NULL), -1);
	CHECK_EQ(show("ev_ok", &tapp_main), -1);
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 0);
	/* No longer an app's page: with nothing shown, nothing more comes */
	dc_exec_run(ex);
	CHECK_EQ(s_got.n, 4);
	controls(ex);
	dc_unsubscribe(sub);
	/* Leave no idle face behind for the memory checks of the next groups */
	font_trim();
}
