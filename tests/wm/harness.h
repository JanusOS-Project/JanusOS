/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the wm tests share: the checks, a finger on the screen, and one function per
 * group.
 *
 * The runner is the gui thread: it alone calls LVGL, and it runs the gui's turns itself with
 * gui_step(). The finger is a pointer input device of the tests' own, in event mode: it is read
 * once per point fed to it, so each point is seen as the test gives it.
 */
#ifndef TESTS_WM_HARNESS_H
#define TESTS_WM_HARNESS_H

#include "apps/apps.h"
#include "lvgl.h"
#include "osal/osal.h"
#include "wm/page_manager.h"

#include <stdbool.h>
#include <stdio.h>

#define RUNNER_PRIO 16
#define STACK_SIZE  (16 * 1024)

extern int test_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			test_failures++;                                         \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			test_failures++;                                                          \
		}                                                                                 \
	} while (0)

/* Called as each frame is drawn, its last part flushed, unless NULL */
extern void (*frame_hook)(void);
/* Called with each part of a frame as it is flushed, RGB565, unless NULL */
extern void (*flush_hook)(const lv_area_t *area, const uint8_t *px);

/* Asked before each step of building a page, by its file, unless NULL: 1 to take the step, or what
 * is to come of it instead, 0 for not yet or -1 (test_language.c) */
extern int (*page_step_hook)(const char *path);

/*
 * The runner's log lines with test_log_match in them, counted in test_log_hits from the last
 * test_log_watch(), which sets the match (NULL for none) and starts the count at 0 (main.c)
 */
extern const char *test_log_match;
extern int test_log_hits;
void test_log_watch(const char *match);

/* ms later, the finger at (x, y), or let go */
void finger(uint32_t ms, int32_t x, int32_t y, bool pressed);
/* A press at (x, y), moved by (dx, dy) in n steps of ms each; and let go, unless hold */
void swipe(int32_t x, int32_t y, int32_t dx, int32_t dy, int n, uint32_t ms, bool hold);
/* ms of time, a turn of the gui every 5 */
void run_for(uint32_t ms);
/* The language in use, as the settings service publishes it; the gui follows in its next turn */
void publish_language(const char *language);

/*
 * The tests' system pages (sys_page.c): one shows TEST_SYS_TEXT, filling it, and counts how often
 * it is made and deleted, tapped and held, its holds taken or not by test_sys_hold_result (0 or
 * -1); it may be made not to hold, with its hold NULL. It leaves crown turns, having no turn
 * operation, until a test installs test_sys_turn, which counts its asks in test_sys_turns, notes
 * the view in test_sys_turn_view, the steps and phases in test_sys_turn_steps and
 * test_sys_turn_phases, and answers test_sys_turn_answer. The other makes a label with
 * TEST_SYS_BROKEN_TEXT, then fails
 */
#define TEST_SYS_TEXT	     "system page"
#define TEST_SYS_BROKEN_TEXT "half built"
extern struct pm_sys_page test_sys_page;
extern const struct pm_sys_page test_sys_broken;
extern int test_sys_created;
extern int test_sys_destroyed;
extern int test_sys_clicked;
extern int test_sys_held;
extern int test_sys_hold_result;
extern lv_obj_t *test_sys_view;
extern lv_obj_t *test_sys_turn_view;
extern int test_sys_turns;
extern int test_sys_turn_steps, test_sys_turn_phases;
extern bool test_sys_turn_answer;

bool test_sys_turn(lv_obj_t *view, const struct wm_input *ev);

void test_layer(void);
/* Built with TEST_NO_TOUCH, there is no finger: this and test_launcher_icons() are all that runs */
void test_no_touch(void);
void test_registry(void);
/* The launcher's cached icons (test_registry.c) */
void test_launcher_icons(void);
void test_am(void);
void test_pm(void);
void test_root(void);
/* The rules that tell a turn of the crown from what a press turns it, alone */
void test_crown_guard(void);
/* Where a crown event goes, and when: spy layers and the menu's ops, then the firmware's layers */
void test_input(void);
/* The same with the firmware's layers, and the pages they show: which one takes a turn */
void test_input_layers(void);
/* A finger that presses the crown over each of those pages, and turns it as it does */
void test_input_press(void);
/* The launcher's crown turns and the haptics they ask for */
void test_launcher_haptics(void);
/* The alerts asked for since its handler of haptics/play is there, which stays for good */
extern unsigned int test_alerts;
/* And how often the search for the watch was to be felt, which the user's switch does not stop */
extern unsigned int test_searches;
/* It keeps so many plays of all groups together: before one that turns the crown much */
void test_plays_forget(void);
/* How many it has */
unsigned int test_plays(void);
/* What that handler answers them */
extern int test_alert_status;
void test_launcher_press(void);
/* The launcher's cached icons in another language (test_registry.c); a page has been built */
void test_launcher_language(void);
/* The frames the launcher opens with, on the same strip */
void test_launcher_frames(void);
void test_launcher_clock(void);
/* Built with TEST_TURN, the only group: the picture of the page a turn of the crown opens, on a
 * display as slow as the watch's, from wm_start() on */
void test_launcher_turn(void);
/* Built with TEST_CONTROL, 1 or 2 for either half of it: the side key over all there is, and the
 * control center with its services played by the test, from wm_start() on */
void test_control(void);
/* The strip's pages in another language, on the strip test_input_layers() leaves */
void test_language(void);
/* While set, no label's text is there yet, as if its outlines were still being read */
extern bool test_texts_wait;
/* Built with TEST_CONTROL, a part of test_control(): the face picker */
void test_picker(void);

/*
 * The tests' system surface (test_surface.c), registered after the hello apps: its root page,
 * staged by the runner, its controller's enters and leaves so far, and what its enter answers,
 * 0 or -1
 */
#define TEST_SURFACE_ROOT "S:system/tsurface/root.xml"
extern const struct apps_desc test_surface_desc;
extern int test_surface_enters, test_surface_leaves, test_surface_answer;
/*
 * Whether its controller was told exactly this since the last time asked, in this order: "leave",
 * and each page closed as "detail:0", its name and the pages open by then; "" for nothing
 */
bool test_surface_told(const char *calls);
/* Through navigation, the launcher and the app manager */
void test_surface(void);
/* A state of the surface's that nobody publishes but test_registry(), what a destination may be
 * there only with */
struct test_there {
	uint8_t kind;
};
extern const struct dc_topic test_surface_there;

/*
 * The surface's other pages, which its actions publish on tsurface/ui: "under", a page to start a
 * stack from, the runner stages it; "detail", opened over it, and "deeper", over that
 */
#define TEST_SURFACE_UNDER "S:system/tsurface/under.xml"
extern const struct dc_topic test_surface_ui;
/* A page closed by each way there is, and what the surface is told, on its pages (test_close.c) */
void test_close(void);
/* A tap on that control of the page the label with text is on opens its page, which slides in all
 * the way: depth pages are open then */
void test_open(const char *text, const char *name, size_t depth);
/* The system notice, over the surface's page "under" (test_notice.c) */
void test_notice(void);

/* A time of day and a moment with its day as text (test_moment.c) */
void test_moment(void);

/* The days of a month, and a day within them (wm/settings/datemath.c) */
void test_datemath(void);
/* Settings' Date & Time page over its root, staged by the runner (test_datetime.c) */
void test_datetime(void);
/* The rows of Settings' root and of the lists over it, and the page each opens (test_rows.c) */
void test_rows(void);
/* Settings' controller, and its root, staged by the runner, with About and Language over General
 * (test_settings.c) */
#define TEST_SETTINGS_ROOT "S:system/preferences/root.xml"
void test_settings(void);
/* The panels a phone brings up, and Settings' Phone page (test_phone.c); after test_settings(),
 * whose handlers Settings needs */
void test_phone(void);
/* A destination opened from the root's page and left to it, by the function, and by a sign over the
 * face (test_visit.c); on the strip and with the surface of test_surface() */
void test_visit(void);
/* Now Playing: its position with a moved clock, and its page, staged by the runner, with the
 * companion's part played (test_music.c) */
#define TEST_MUSIC_ROOT "S:system/music/root.xml"
void test_music_position(void);
void test_music(void);
/* The gate for alerts (test_alert.c); after test_phone(), whose panels are in its way */
void test_alert(void);
/* Breathe's controller and its page, staged by the runner, with a clock that the test moves
 * (test_breathe.c) */
#define TEST_BREATHE_ROOT "S:system/breathe/root.xml"
void test_breathe(void);
/* Settings' pages with switches, choices, times of the day and Do Not Disturb, the same way
 * (test_preferences.c) */
void test_preferences(void);
/* The pictures of Settings' pages at rest, ready for the slide back (test_still.c) */
void test_still_pages(void);
/* Quarters of an hour of steps as hours and days (wm/steps/buckets.c) */
void test_buckets(void);
/* The steps' controller and its page, staged by the runner (test_steps.c) */
#define TEST_STEPS_ROOT "S:system/steps/root.xml"
void test_steps(void);
/* Quarters of an hour of heart rates as hours, and the limits of their charts (wm/heart/rates.c) */
void test_rates(void);
/* The heart rate's controller and its page, staged by the runner (test_heart.c); after
 * test_registry(), which has the watch without the sensor */
#define TEST_HEART_ROOT "S:system/heart/root.xml"
void test_heart(void);

/*
 * A system surface and an application that need a phone which rings (test_need.c), registered after
 * tsurface and hidden from the launcher, and all there is to them while the phone cannot. With
 * operations of its own in the place of the launcher's, so it comes last
 */
extern const struct apps_desc test_need_surface;
extern const struct apps_desc test_need_app;
void test_need(void);

#endif /* TESTS_WM_HARNESS_H */
