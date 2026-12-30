// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Text tests: our text format, language packs and their lookup order, templates and their
 * filters, the system's language packs, and the pure line breaking and emoji segmentation. No
 * screen: LVGL runs without a display. The system's packs are on /sys as the firmware has
 * them; a watch face's are the test's own (sys/). The values templates name are subjects the
 * test registers itself, where bind would register the system's.
 */
#include "harness.h"

#include "gui/text.h"
#include "loader/loader.h"
#include "osal/osal.h"
#include "text/text.h"
#include "zephyr/sysfs.h"

#include <stdlib.h>

#define RUNNER_PRIO 16
#define STACK_SIZE  (16 * 1024)

int test_failures;

lv_subject_t *s_num, *s_str, *s_wday, *s_epoch, *s_hour, *s_minute, *s_hour12;
static char s_str_buf[2][32];

const char *render(const char *src)
{
	static char buf[256];

	gui_text_render(src, 0, buf, sizeof(buf));
	return buf;
}

static void add(const char *name, lv_subject_t *s)
{
	if (loader_subject(NULL, name, s) != 0) {
		printf("cannot register %s\n", name);
		exit(1);
	}
}

static void add_subjects(void)
{
	s_num = lv_subject_create(LV_SUBJECT_TYPE_INT);
	s_wday = lv_subject_create(LV_SUBJECT_TYPE_INT);
	s_epoch = lv_subject_create(LV_SUBJECT_TYPE_INT);
	s_hour = lv_subject_create(LV_SUBJECT_TYPE_INT);
	s_minute = lv_subject_create(LV_SUBJECT_TYPE_INT);
	s_hour12 = lv_subject_create(LV_SUBJECT_TYPE_INT);
	s_str = lv_subject_create(LV_SUBJECT_TYPE_STRING);
	if (!s_num || !s_str || !s_wday || !s_epoch || !s_hour || !s_minute || !s_hour12)
		exit(1);
	lv_subject_set_int(s_hour, 10);
	lv_subject_set_int(s_minute, 9);
	lv_subject_set_string_buffer_static(s_str, s_str_buf[0], s_str_buf[1],
					    sizeof(s_str_buf[0]));
	add("t.num", s_num);
	add("t.str", s_str);
	add("t.wday", s_wday);
	add("time/clock.epoch", s_epoch);
	add("time/clock.hour", s_hour);
	add("time/clock.minute", s_minute);
	add("settings/locale.hour12", s_hour12);
}

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;

	fn();
	printf("%s - %s\n", test_failures == before ? "ok" : "not ok", name);
}

static void runner(void *arg)
{
	(void)arg;
	lv_init();
	gui_sys_register();
	loader_init();
	add_subjects();
	text_init();

	run("text format", test_format);
	run("language packs", test_lang);
	run("templates", test_tpl);
	run("filters", test_filters);
	run("the system's language packs", test_packs);
	run("line breaking", test_break);
	run("emoji", test_emoji);

	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}

int main(void)
{
	osal_kernel_init();
	if (osal_thread_create("runner", runner, NULL, STACK_SIZE, RUNNER_PRIO) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
