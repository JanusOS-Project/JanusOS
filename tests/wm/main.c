// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the layer stack, the app manager, the page manager and the root, with the apps the
 * firmware has and destinations of the tests' own after them, the catalog registered here.
 * The gui draws on a display that shows nothing: it renders into a buffer in memory, and the
 * flush only says it is done. The log goes through a wrapper of the tests' own, which counts the
 * runner's lines that have test_log_match in them.
 */
#include "harness.h"
#include "settings_pages.h"

#include "apps/apps.h"
#include "gui/face.h"
#include "gui/gui.h"
#include "gui/preload.h"
#include "music/music.h"
#include "osal/log.h"
#include "runtime/app.h"
#include "breathe/breathe.h"
#include "heart/heart.h"
#include "settings/settings.h"
#include "steps/steps.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/topics.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>

#define W     240
#define H     240
#define LINES 24

/* Built as for a board without a touch panel */
#ifdef TEST_NO_TOUCH
#define NO_TOUCH true
#else
#define NO_TOUCH false
#endif

int test_failures;
const char *test_log_match;
int test_log_hits;

/* The runner, the gui thread, whose log lines are counted */
static k_tid_t s_runner;

void __real_osal_vlog(const struct osal_log_module *module, unsigned int level, const char *fmt,
		      va_list ap);
void __wrap_osal_vlog(const struct osal_log_module *module, unsigned int level, const char *fmt,
		      va_list ap);

/* Every log line, through the linker (CMakeLists.txt): a line of the runner's with test_log_match
 * in it is counted, then each goes on to the log unchanged */
void __wrap_osal_vlog(const struct osal_log_module *module, unsigned int level, const char *fmt,
		      va_list ap)
{
	char line[160];
	va_list copy;

	if (test_log_match != NULL && k_current_get() == s_runner) {
		va_copy(copy, ap);
		vsnprintf(line, sizeof(line), fmt, copy);
		va_end(copy);
		if (strstr(line, test_log_match) != NULL)
			test_log_hits++;
	}
	__real_osal_vlog(module, level, fmt, ap);
}

void test_log_watch(const char *match)
{
	test_log_match = match;
	test_log_hits = 0;
}

static uint16_t s_buf[W * LINES];
static lv_indev_t *s_finger;
static lv_indev_data_t s_data;

void (*frame_hook)(void);
void (*flush_hook)(const lv_area_t *area, const uint8_t *px);

static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
	if (flush_hook != NULL)
		flush_hook(area, px);
	if (frame_hook != NULL && lv_display_flush_is_last(disp))
		frame_hook();
	lv_display_flush_ready(disp);
}

static lv_display_t *display_create(void)
{
	lv_display_t *disp = lv_display_create(W, H);

	lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(disp, s_buf, NULL, sizeof(s_buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, flush);
	return disp;
}

static void read_finger(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	*data = s_data;
}

void finger(uint32_t ms, int32_t x, int32_t y, bool pressed)
{
	if (ms > 0)
		osal_sleep_ms(ms);
	s_data.point.x = x;
	s_data.point.y = y;
	s_data.state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
	lv_indev_read(s_finger);
}

void swipe(int32_t x, int32_t y, int32_t dx, int32_t dy, int n, uint32_t ms, bool hold)
{
	finger(0, x, y, true);
	for (int i = 1; i <= n; i++)
		finger(ms, x + dx * i / n, y + dy * i / n, true);
	if (!hold)
		finger(ms, x + dx, y + dy, false);
}

void run_for(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		osal_sleep_ms(5);
		gui_step();
	}
}

void publish_language(const char *language)
{
	struct dc_settings_locale l = { 0 };

	strncpy(l.language, language, sizeof(l.language) - 1);
	CHECK_EQ(dc_publish(&dc_settings_locale, &l, sizeof(l)), DC_OK);
}

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;
	uint32_t t0 = osal_time_ms();

	fn();
	printf("%s - %s (at %u ms, took %u ms)\n", test_failures == before ? "ok" : "not ok", name,
	       (unsigned int)t0, (unsigned int)(osal_time_ms() - t0));
}

static const char *const fixtures[] = {
	"S:test/tpm/p1.xml",	  "S:test/tpm/p2.xml",
	"S:test/tpm/p3.xml",	  "S:test/tpm/p4.xml",
	"S:apps/hello0/main.xml", "S:apps/hello0/second.xml",
	"S:apps/hello1/main.xml", "S:apps/hello2/main.xml",
	"S:apps/hello3/main.xml", "S:apps/hello3/second.xml",
	TEST_SURFACE_ROOT,	  TEST_SURFACE_UNDER,
	TEST_SETTINGS_ROOT,	  TEST_STEPS_ROOT,
	TEST_BREATHE_ROOT,	  TEST_MUSIC_ROOT,
	TEST_HEART_ROOT,
};

static __maybe_unused void stage_fixtures(unsigned first, unsigned end, bool release)
{
	for (unsigned i = first; i < end; i++) {
		const char *path = fixtures[i];
		enum gui_load state = GUI_LOADING;

		if (release) {
			gui_preload_release(path);
			continue;
		}
		for (unsigned j = 0; j < 500 && state == GUI_LOADING; j++) {
			state = gui_preload(path, path);
			osal_sleep_ms(2);
		}
		CHECK_EQ(state, GUI_READY);
	}
}

/* What the gui holds for the fixtures' owners, apart from the staging and the release, so that a
 * missing one of either is seen: staged, each owner's XML is there, NUL-terminated bytes that
 * begin as XML; released, nothing is */
static __maybe_unused void check_fixtures(unsigned first, unsigned end, bool staged)
{
	for (unsigned i = first; i < end; i++) {
		size_t size = 0;
		const char *data = gui_preload_data(fixtures[i], &size);

		if (!staged) {
			if (data) {
				printf("  FAIL: %s is still staged\n", fixtures[i]);
				test_failures++;
			}
			continue;
		}
		if (!data || !size || data[size] || data[0] != '<') {
			printf("  FAIL: %s is not staged as XML (%u bytes)\n", fixtures[i],
			       (unsigned int)size);
			test_failures++;
		}
	}
}

static void runner(void *arg)
{
	(void)arg;
	s_runner = k_current_get();
	lv_init();
	lv_tick_set_cb(osal_time_ms);
	lv_delay_set_cb(osal_sleep_ms);
#if defined(TEST_TURN) || defined(TEST_CONTROL)
	if (gui_face_prepare_settings() != 0) {
		printf("cannot load the face settings\n");
		exit(1);
	}
#endif
	if (gui_init(display_create()) != 0) {
		printf("cannot start the gui\n");
		exit(1);
	}
	if (rtm_init() != RTM_OK) {
		printf("cannot start the runtime\n");
		exit(1);
	}
	if (NO_TOUCH) {
		run("launcher icons", test_launcher_icons);
		run("no touch", test_no_touch);
	} else {
		s_finger = lv_indev_create();
		lv_indev_set_type(s_finger, LV_INDEV_TYPE_POINTER);
		lv_indev_set_read_cb(s_finger, read_finger);
		lv_indev_set_mode(s_finger, LV_INDEV_MODE_EVENT);

#ifdef TEST_TURN
		run("launcher turn", test_launcher_turn);
#elif defined(TEST_CONTROL)
		run("control center", test_control);
#else
		run("layer", test_layer);
		run("crown guard", test_crown_guard);
		run("crown", test_input);
		run("registry", test_registry);
		run("launcher icons", test_launcher_icons);
		run("app manager", test_am);
		stage_fixtures(0, 6, false);
		run("page manager", test_pm);
		stage_fixtures(0, 6, true);
		stage_fixtures(4, 9, false);
		run("root", test_root);
		stage_fixtures(4, 9, true);
		/* hello3's second page, which the crown turns under the app layer */
		stage_fixtures(9, 10, false);
		run("crown layers", test_input_layers);
		run("crown press", test_input_press);
		/* hello3's second page goes, and the pages the root shows are staged again for the
		 * launcher's launches, each checked on its own before and after */
		check_fixtures(9, 10, true);
		stage_fixtures(9, 10, true);
		check_fixtures(9, 10, false);
		check_fixtures(4, 9, false);
		stage_fixtures(4, 9, false);
		check_fixtures(4, 9, true);
		run("launcher haptics", test_launcher_haptics);
		run("launcher press", test_launcher_press);
		run("launcher language", test_launcher_language);
		run("launcher frames", test_launcher_frames);
		run("strip language", test_language);
		stage_fixtures(4, 9, true);
		check_fixtures(4, 9, false);
		/* The surface's page, which navigation builds at once */
		stage_fixtures(10, 11, false);
		run("system surface", test_surface);
		stage_fixtures(10, 11, true);
		check_fixtures(10, 11, false);
		run("a visit", test_visit);
		/* The surface's page a stack starts from, which the page manager builds at once;
		 * the pages over it are staged as they open */
		stage_fixtures(11, 12, false);
		run("closing a page", test_close);
		run("system notice", test_notice);
		stage_fixtures(11, 12, true);
		check_fixtures(11, 12, false);
		run("moments", test_moment);
		run("date limits", test_datemath);
		run("steps by hour and day", test_buckets);
		/* Settings' root; the pages over it are staged as they open */
		lv_display_set_resolution(lv_display_get_default(), PANEL_W, PANEL_H);
		stage_fixtures(12, 13, false);
		run("date and time", test_datetime);
		run("pictures of pages at rest", test_still_pages);
		run("rows of settings", test_rows);
		run("settings", test_settings);
		run("phone", test_phone);
		run("alerts", test_alert);
		run("preferences", test_preferences);
		stage_fixtures(12, 13, true);
		check_fixtures(12, 13, false);
		stage_fixtures(13, 14, false);
		run("steps", test_steps);
		stage_fixtures(13, 14, true);
		check_fixtures(13, 14, false);
		stage_fixtures(14, 15, false);
		run("breathe", test_breathe);
		stage_fixtures(14, 15, true);
		check_fixtures(14, 15, false);
		run("music: the position", test_music_position);
		stage_fixtures(15, 16, false);
		run("music", test_music);
		stage_fixtures(15, 16, true);
		check_fixtures(15, 16, false);
		run("heart rates by hour", test_rates);
		stage_fixtures(16, 17, false);
		run("heart rate", test_heart);
		stage_fixtures(16, 17, true);
		check_fixtures(16, 17, false);
		/* The app the launcher opens */
		stage_fixtures(4, 9, false);
		run("launcher clock", test_launcher_clock);
		stage_fixtures(4, 9, true);
		/* It takes the launcher's place, for good */
		run("needs of a phone", test_need);
#endif
	}

	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}

#ifndef TEST_CONTROL
/* Steps, Now Playing and the heart rate, which are launched as well (test_steps.c, test_music.c,
 * test_heart.c), but hidden: the tests count on the launcher's cells */
static struct apps_desc hidden_steps, hidden_music, hidden_heart;
#endif

/* The apps for tests, then destinations of these alone; before the topic table, which has theirs */
static int register_catalog(void)
{
#ifdef TEST_CONTROL
	/* What the center opens, and what it lies over */
	static const struct apps_desc *const own[] = { &settings_desc, &steps_desc, &breathe_desc };
#else
	static const struct apps_desc *const own[] = { &test_surface_desc, &test_need_surface,
						       &test_need_app,	   &hidden_steps,
						       &hidden_music,	   &hidden_heart };
#endif
	static const struct apps_desc *catalog[12];
	size_t n = 0;

#ifndef TEST_CONTROL
	hidden_steps = steps_desc;
	hidden_steps.flags |= APP_HIDDEN;
	hidden_music = music_desc;
	hidden_music.flags |= APP_HIDDEN;
	hidden_heart = heart_desc;
	hidden_heart.flags |= APP_HIDDEN;
#endif
	if (apps_builtin_count + DC_ARRAY_SIZE(own) > DC_ARRAY_SIZE(catalog))
		return -1;
	for (size_t i = 0; i < apps_builtin_count; i++)
		catalog[n++] = apps_builtin[i];
	for (size_t i = 0; i < DC_ARRAY_SIZE(own); i++)
		catalog[n++] = own[i];
	return apps_register(catalog, n);
}

/* The catalog's topics and those of the firmware's surfaces, whose controllers and pages are tested
 * without them in the catalog, where they would take cells from the launcher the tests count on */
static const struct dc_topic **topic_table(size_t *n)
{
#ifdef TEST_CONTROL
	return apps_topic_table(n);
#else
	static const struct apps_desc *const surfaces[] = { &settings_desc, &breathe_desc };
	const struct dc_topic **catalog = apps_topic_table(n), **table = NULL;
	size_t more = 0;

	for (size_t i = 0; i < DC_ARRAY_SIZE(surfaces); i++)
		more += surfaces[i]->ntopics + 1;
	if (catalog)
		table = osal_malloc((*n + more) * sizeof(*table));
	if (table) {
		memcpy(table, catalog, *n * sizeof(*table));
		for (size_t i = 0; i < DC_ARRAY_SIZE(surfaces); i++) {
			for (size_t k = 0; k < surfaces[i]->ntopics; k++)
				table[(*n)++] = surfaces[i]->topics[k];
			if (surfaces[i]->events)
				table[(*n)++] = surfaces[i]->events;
		}
	}
	osal_free(catalog);
	return table;
#endif
}

int main(void)
{
	size_t n;
	const struct dc_topic **table;

	osal_kernel_init();
	if (register_catalog() != 0) {
		printf("cannot register the catalog\n");
		return 1;
	}
	table = topic_table(&n);
	if (!table || dc_init(table, n) != DC_OK) {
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
