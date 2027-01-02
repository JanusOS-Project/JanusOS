// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the main loop and executor, drive S:, XML, the data bridge, text, our own elements
 * and apps' pages. The gui draws on a display that shows nothing: it renders into a buffer in
 * memory, and the flush only says it is done. The pages and files the tests read are in the
 * test's own /sys, sys/.
 */
#include "harness.h"

#include "gui/gui.h"
#include "loader/loader.h"

#include "datacenter/fields.h"
#include "datacenter/topics/topics.h"
#include "lvgl.h"
#include "runtime/abi.h"

#include <stdlib.h>
#include <string.h>

#define W     240
#define H     240
#define LINES 24

int test_failures;

enum gui_load wait_ready(const void *owner, const char *path)
{
	for (unsigned i = 0; i < 1000; i++) {
		enum gui_load r = gui_preload(owner, path);
		if (r != GUI_LOADING)
			return r;
		osal_sleep_ms(2);
	}
	CHECK(false);
	return GUI_LOAD_FAILED;
}

int test_component(const char *name, const char *path)
{
	int owner = 0, result;

	wait_ready(&owner, path);
	result = loader_component(name, path);
	gui_preload_release(&owner);
	return result;
}

static const struct dc_field count_fields[] = {
	DC_FIELD(struct test_count, n, DC_S32),
};

DC_STATE_DEFINE(test_count, "test/count", struct test_count, count_fields);

static const struct dc_field main_fields[] = {
	DC_FIELD(struct test_main, count, DC_S32),
	DC_FIELD(struct test_main, label, DC_STR),
};

DC_STATE_DEFINE(tapp_main, "tapp/main", struct test_main, main_fields);
DC_STATE_DEFINE(other_main, "other/main", struct test_main, main_fields);

static const struct dc_field edit_fields[] = {
	DC_FIELD(struct test_edit, day, DC_S32),
	DC_FIELD(struct test_edit, max_day, DC_S32),
};

DC_STATE_DEFINE(tapp_edit, "tapp/edit", struct test_edit, edit_fields);

static const struct dc_field shape_fields[] = {
	DC_FIELD(struct test_shapes, value, DC_S32), DC_FIELD(struct test_shapes, most, DC_S32),
	DC_FIELD(struct test_shapes, mark, DC_S32),  DC_FIELD(struct test_shapes, hours, DC_U16S),
	DC_FIELD(struct test_shapes, from, DC_U16S), DC_FIELD(struct test_shapes, few, DC_U16S),
};

DC_STATE_DEFINE(test_shapes, "test/shapes", struct test_shapes, shape_fields);

static const struct dc_field event_fields[] = {
	DC_FIELD(struct rtm_event, callback, DC_STR),
	DC_FIELD(struct rtm_event, user_data, DC_STR),
	DC_FIELD(struct rtm_event, code, DC_U32),
};

DC_EVENT_DEFINE(tapp_ui, "tapp/ui", struct rtm_event, 16, event_fields);

/* The system's topics, then the tests' own */
static const struct dc_topic **s_table;

static uint16_t s_buf[W * LINES];

struct name_seen {
	const char *name;
};

static void find_current(const char *name, bool is_current, void *user)
{
	struct name_seen *seen = user;

	if (is_current)
		seen->name = name;
}

const char *thread_name(void)
{
	struct name_seen seen = { "?" };

	osal_thread_foreach(find_current, &seen);
	return seen.name;
}

struct subs_seen {
	const struct dc_topic *t;
	unsigned int n;
};

static void count_subs(const struct dc_topic_info *info, void *user)
{
	struct subs_seen *seen = user;

	if (info->t == seen->t)
		seen->n = info->subscribers;
}

unsigned int subscribers(const struct dc_topic *t)
{
	struct subs_seen seen = { t, 0 };

	dc_foreach(count_subs, &seen);
	return seen.n;
}

const char *text_of(lv_obj_t *obj, const char *name)
{
	lv_obj_t *label = lv_obj_find_by_name(obj, name);

	return label != NULL ? lv_label_get_text(label) : "(none)";
}

static unsigned int s_frames;

static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
	LV_UNUSED(area);
	LV_UNUSED(px);
	if (lv_display_flush_is_last(disp))
		s_frames++;
	lv_display_flush_ready(disp);
}

unsigned int frames_drawn(void)
{
	return s_frames;
}

static lv_display_t *display_create(void)
{
	lv_display_t *disp = lv_display_create(W, H);

	lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(disp, s_buf, NULL, sizeof(s_buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, flush);
	return disp;
}

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;
	uint32_t t0 = osal_time_ms();

	fn();
	printf("%s - %s (at %u ms, took %u ms)\n", test_failures == before ? "ok" : "not ok", name,
	       (unsigned int)t0, (unsigned int)(osal_time_ms() - t0));
}

static void runner(void *arg)
{
	(void)arg;
	lv_init();
	lv_tick_set_cb(osal_time_ms);
	lv_delay_set_cb(osal_sleep_ms);
	if (gui_init(display_create()) != 0) {
		printf("cannot start the gui\n");
		exit(1);
	}

#ifndef CONFIG_JANUS_RESOURCE_OVERRIDES
	run("resources on /user passed over", test_sys_only);
#elif defined(CONFIG_JANUS_PRELOAD_LEDGER)
	run("staging ledger", test_staging);
	run("staging: the worker settled", test_staging_settled);
	run("font faces and views", test_fonts);
	run("staging: read ahead", test_staging_ahead);
#else
#ifdef CONFIG_JANUS_GUI_PROFILE
	run("UI trace", test_trace);
#endif
	run("drive S:", test_sys);
	run("source", test_source);
	run("page version 2", test_source_v2);
	run("page version 2: fonts resolved on the worker", test_source_v2_fonts);
	run("page version 2: a Font and a text style of one name", test_source_v2_kinds);
	run("page version 2: no default under a root that names its font",
	    test_source_v2_no_default);
	run("page version 2: text staged by READY", test_source_v2_text);
	run("page version 2: fonts from /user", test_source_v2_user);
	run("page crown targets", test_source_crown);
	run("Picker ranges and wrapping, as the reader sees them", test_source_picker);
	run("repeated rows and string When, as the reader sees them", test_source_repeat);
	run("values as shapes, as the reader sees them", test_source_shapes);
	/* Before any other group draws with a font view */
	run("font faces and views", test_fonts);
	run("xml", test_xml);
	run("bind", test_bind);
	run("text", test_text);
	run("line breaking and emoji", test_wrap);
	run("app pages", test_app_page);
	run("app pages: events", test_app_events);
	run("app pages: <page_open>", test_page_open);
	run("app pages: close", test_page_close);
	run("after a frame", test_frame);
	run("rgb565 shrink", test_rgb565);
	run("a picture made soft", test_blur);
	run("follow", test_follow);
	run("ticks", test_ticks);
	run("jpeg", test_jpeg);
	run("what comes and goes, runs through, and is a picture", test_elements);
	run("honeycomb", test_honeycomb);
	run("breath: time", test_breath);
	run("breath: picture", test_breath_picture);
	run("breath: element", test_breath_element);
	run("heart", test_heart);
	run("transition", test_transition);
	run("sheet", test_sheet);
	run("pictures of pages at rest", test_still);
	run("gesture", test_gesture);
	run("pointer", test_pointer);
	run("crown targets", test_crown);
	run("Picker ranges and wrapping", test_picker);
	run("wheel", test_wheel);
	run("repeated rows and string When", test_repeat);
	run("scroll indicator", test_indicator);
	run("scroller", test_scroller);
	run("scroll picture", test_scroll);
	run("the focused state painted", test_paint);
	run("the look of a finger on what takes taps", test_press_look);
	run("the size of what takes taps under a finger", test_press_size);
	run("values as shapes", test_values_as_shapes);
	run("a value that is set", test_slider);
	/* Last before the main loop: it mounts /user for its type scale */
	run("page version 2: built by the GUI", test_page_v2);
	/* Last: it leaves the gui's main loop running on a thread of its own */
	run("main loop", test_loop);
#endif

	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}

int main(void)
{
	size_t n = 0;

	osal_kernel_init();
	s_table = osal_malloc((dc_topic_count + 6) * sizeof(*s_table));
	if (s_table == NULL) {
		printf("no memory for the topics\n");
		return 1;
	}
	for (size_t i = 0; i < dc_topic_count; i++)
		s_table[n++] = dc_topics[i];
	s_table[n++] = &test_count;
	s_table[n++] = &tapp_main;
	s_table[n++] = &other_main;
	s_table[n++] = &tapp_edit;
	s_table[n++] = &tapp_ui;
	s_table[n++] = &test_shapes;
	if (dc_init(s_table, n) != DC_OK) {
		printf("cannot start the data center\n");
		return 1;
	}
	if (osal_thread_create("runner", runner, NULL, STACK_SIZE, RUNNER_PRIO) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
