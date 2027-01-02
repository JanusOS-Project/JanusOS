/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the gui tests share: the checks, the topics they publish, and one function
 * per group.
 *
 * The runner is the gui thread: it alone calls LVGL, and it runs the gui's turns itself with
 * step(), so that each check sees what one turn did. Only the last group starts a thread of its
 * own on the gui's main loop.
 */
#ifndef TESTS_GUI_HARNESS_H
#define TESTS_GUI_HARNESS_H

#include "../common/check.h"
#include "datacenter/datacenter.h"
#include "lvgl.h"
#include "gui/preload.h"
#include "osal/osal.h"

#include <stdatomic.h>

#define RUNNER_PRIO 16
#define LOOP_PRIO   15
#define STACK_SIZE  (16 * 1024)

/* Only the fixture runner can wait synchronously for the worker. */
enum gui_load wait_ready(const void *owner, const char *path);
int test_component(const char *name, const char *path);

/* A topic of the tests' own, with one int field */
struct test_count {
	int32_t n;
};

extern const struct dc_topic test_count;

/* The state topic of the test apps "tapp" and "other": tapp/main and other/main */
struct test_main {
	int32_t count;
	char label[8];
};

extern const struct dc_topic tapp_main, other_main;

/* The state topic tapp/edit, whose max_day a range Picker takes as its upper limit and whose
 * day it shows */
struct test_edit {
	int32_t day;
	int32_t max_day;
};

extern const struct dc_topic tapp_edit;

/* The state topic test/shapes: a value, its maximum, a mark and a series */
#define TEST_HOURS 8

struct test_shapes {
	int32_t value;
	int32_t most;
	int32_t mark;
	uint16_t hours[TEST_HOURS];
	/* Where each begins; and a series of another length */
	uint16_t from[TEST_HOURS];
	uint16_t few[TEST_HOURS / 2];
};

extern const struct dc_topic test_shapes;

/* The event topic of the test app "tapp", tapp/ui, of struct rtm_event */
extern const struct dc_topic tapp_ui;

/* Subscriptions to a topic right now */
unsigned int subscribers(const struct dc_topic *t);
/* The text of the label named name in obj, or "(none)" */
const char *text_of(lv_obj_t *obj, const char *name);

/* The name of the thread that calls it */
const char *thread_name(void);

/* Frames the display has flushed, the last part of each */
unsigned int frames_drawn(void);

void test_sys(void);
/* Alone in a build that does not read the resources of /user */
void test_sys_only(void);
void test_source(void);
void test_source_v2(void);
void test_source_v2_fonts(void);
void test_source_v2_kinds(void);
void test_source_v2_no_default(void);
void test_source_v2_text(void);
void test_source_v2_user(void);
void test_source_crown(void);
void test_source_picker(void);
void test_source_repeat(void);
void test_source_shapes(void);
void test_xml(void);
void test_bind(void);
void test_app_page(void);
void test_app_events(void);
void test_page_open(void);
void test_page_close(void);
void test_frame(void);
void test_trace(void);
void test_transition(void);
void test_sheet(void);
void test_still(void);
void test_rgb565(void);
void test_blur(void);
void test_follow(void);
void test_ticks(void);
void test_jpeg(void);
void test_elements(void);
void test_wheel(void);
/* When the pulses asked for since the last call were asked for, in ms: how many, which the spy of
 * test_crown.c takes in the haptics service's place */
unsigned test_pulses(uint32_t *at_ms, bool *edge, unsigned most);
void test_honeycomb(void);
void test_breath(void);
void test_breath_picture(void);
void test_breath_element(void);
/* The Heart element and what it is made of (test_heart.c) */
void test_heart(void);
void test_gesture(void);
void test_pointer(void);
void test_crown(void);
void test_picker(void);
void test_repeat(void);
void test_indicator(void);
void test_scroller(void);
void test_scroll(void);
void test_text(void);
void test_wrap(void);
void test_fonts(void);
void test_page_v2(void);
void test_paint(void);
void test_press_look(void);
void test_press_size(void);
void test_values_as_shapes(void);
void test_slider(void);
void test_loop(void);

/* Bytes every thread has read through fs_read(), counted by test_xml.c's wrapper */
extern atomic_uint test_read_bytes;
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
void test_staging(void);
void test_staging_settled(void);
void test_staging_ahead(void);

/*
 * test_staging.c paces the preload worker's file reads to observe a
 * request while it is READING. Reads by the exempt thread, the runner,
 * pass untouched; every other read sleeps delay_ms first and, while hold
 * is set, waits for one credit. waiting counts reads stopped there. The
 * gate is inert while exempt is NULL.
 */
struct read_gate {
	const void *exempt;
	atomic_int delay_ms;
	atomic_bool hold;
	atomic_int credits;
	atomic_int waiting;
};

extern struct read_gate read_gate;
#endif

#endif /* TESTS_GUI_HARNESS_H */
