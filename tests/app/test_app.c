// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * End to end: the apps as the firmware runs them, started by the window management on its strip,
 * the watch face, a system page, and hello0 to hello3, their pages in the gui and their code apps
 * in user mode; the
 * time and the battery published as the services would. A finger of the test's own drags from
 * app to app and taps buttons, through LVGL and the gestures as a real one would; taps go
 * through the gui and the datacenter to the app in front, and its count comes back the same way.
 * It also tells what the apps and a slide take: memory, and how long a frame of a drag is.
 *
 * The runner is the gui thread: it alone calls LVGL, and runs the gui's turns itself. The gui
 * draws on a display that shows nothing, the size of the simulator's screen. The apps run below
 * it, whenever it sleeps.
 */
#include "../support/lifecycle.h"
#include "apps/apps.h"
#include "gui/gui.h"
#include "gui/face.h"
#include "gui/transition.h"
#include "runtime/app.h"
#include "wm/app_manager.h"
#include "wm/navigation.h"
#include "wm/face.h"
#include "wm/layer.h"
#include "wm/page_manager.h"
#include "wm/root.h"

#include "datacenter/topics/topics.h"
#include "lvgl.h"
#include "osal/osal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GUI_PRIO   16
#define STACK_SIZE (16 * 1024)
#define W	   410
#define H	   494
#define LINES	   24
#define N	   4

static int s_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			s_failures++;                                            \
		}                                                                \
	} while (0)

/* The apps of the strip */
static const char *const s_strip[N] = { "hello0", "hello1", "hello2", "hello3" };
/* The strip as the root takes it: the watch face first */
static const struct root_entry s_places[N + 1] = {
	ROOT_SYS(&face_page), ROOT_APP("hello0"), ROOT_APP("hello1"),
	ROOT_APP("hello2"),   ROOT_APP("hello3"),
};

static uint16_t s_buf[W * LINES];
static lv_indev_t *s_finger;
static lv_indev_data_t s_data;

static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
	LV_UNUSED(area);
	LV_UNUSED(px);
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

/* ms later, the finger at (x, y), or let go; read at once, as LVGL would read it then */
static void finger(uint32_t ms, int32_t x, int32_t y, bool pressed)
{
	if (ms > 0)
		osal_sleep_ms(ms);
	s_data.point.x = x;
	s_data.point.y = y;
	s_data.state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
	lv_indev_read(s_finger);
}

/* A press at (x, y), moved by dx in n steps, a gui turn after each */
static void drag(int32_t x, int32_t y, int32_t dx, int n)
{
	finger(0, x, y, true);
	for (int i = 1; i <= n; i++) {
		finger(25, x + dx * i / n, y, true);
		gui_step();
	}
}

/* Whether the root has the pages of the app in the middle and of those beside it */
static bool built(void)
{
	size_t i = root_index();

	return root_host(i) != NULL && (i == 0 || root_host(i - 1) != NULL) &&
	       (i + 1 == N || root_host(i + 1) != NULL);
}

/* Turns of the gui, 5 ms apart, until a slide is over and the root has its new neighbour */
static void settle(void)
{
	for (int i = 0; i < 200 && (tr_busy() || pm_open_pending() || !built()); i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	CHECK(!tr_busy());
	CHECK(!pm_open_pending());
	CHECK(built());
}

/* Over to the next app, dir -1, or the one before, dir 1: half the screen, let go */
static void swipe(int dir)
{
	int32_t x = dir < 0 ? W * 3 / 4 : W / 4;

	drag(x, H / 2, dir * W / 2, 8);
	finger(25, x + dir * W / 2, H / 2, false);
	settle();
}

static bool visible(lv_obj_t *obj)
{
	for (; obj != NULL; obj = lv_obj_get_parent(obj)) {
		if (lv_obj_is_hidden(obj))
			return false;
	}
	return true;
}

/* The object shown that is a label with text, or is named name; the others are NULL */
struct find {
	const char *text;
	const char *name;
	lv_obj_t *found;
};

static lv_obj_tree_walk_res_t find_cb(lv_obj_t *obj, void *user)
{
	struct find *f = user;

	if (lv_obj_is_hidden(obj))
		return LV_OBJ_TREE_WALK_SKIP_CHILDREN;
	if (f->text != NULL && lv_obj_check_type(obj, &lv_label_class) &&
	    strcmp(lv_label_get_text(obj), f->text) == 0)
		f->found = obj;
	if (f->name != NULL && lv_obj_get_name(obj) != NULL &&
	    strcmp(lv_obj_get_name(obj), f->name) == 0)
		f->found = obj;
	return LV_OBJ_TREE_WALK_NEXT;
}

static lv_obj_t *find(const char *text, const char *name)
{
	struct find f = { text, name, NULL };

	lv_obj_tree_walk(lv_screen_active(), find_cb, &f);
	return f.found;
}

static bool shown(const char *text)
{
	lv_obj_t *obj = find(text, NULL);

	return obj != NULL && visible(obj);
}

/* Turns of the gui until text is shown, a ms apart, at most 100; how many ms it took, or -1 */
static int until_shown(const char *text)
{
	for (int ms = 0; ms <= 100; ms++) {
		if (shown(text))
			return ms;
		osal_sleep_ms(1);
		gui_step();
	}
	printf("  \"%s\" never shown\n", text);
	return -1;
}

/* A tap of the finger on the middle of the button shown with this name */
static void tap(const char *name)
{
	lv_obj_t *b = find(NULL, name);
	lv_area_t a;

	CHECK(b != NULL);
	if (b == NULL)
		return;
	lv_obj_get_coords(b, &a);
	finger(0, (a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, true);
	finger(30, (a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, false);
	gui_step();
}

/*
 * The app in the middle, in front, the others suspended, or with the watch face (mid NULL) none
 * in front; and what is on top of it
 */
static void check_wm(const char *mid, size_t depth, const char *top)
{
	const struct am_app *m = mid ? am_find(mid) : NULL;
	static bool visited[N];

	CHECK(am_find(root_current()) == m);
	CHECK(am_foreground() == m);
	for (size_t i = 0; i < N; i++) {
		const struct am_app *a = am_find(s_strip[i]);

		visited[i] |= a == m;
		CHECK(am_state(a) == (a == m	 ? AM_FOREGROUND :
				      visited[i] ? AM_SUSPENDED :
						   AM_REGISTERED));
	}
	CHECK(pm_depth() == depth);
	CHECK(layer_top() != NULL && strcmp(layer_top()->name, top) == 0);
}

static void set_time(int hour, int minute)
{
	struct dc_time_clock c = { .hour = (uint8_t)hour, .minute = (uint8_t)minute };

	CHECK(dc_publish(&dc_time_clock, &c, sizeof(c)) == DC_OK);
}

/*
 * The x of the two pictures on a page's stage during its slide, the left one's first. Whether they
 * are there, and none of the pages is shown itself
 */
static bool pictures(lv_obj_t *home, int32_t x[2])
{
	lv_obj_t *stage = lv_obj_get_parent(home);
	unsigned int n = 0;

	lv_obj_update_layout(stage);
	for (uint32_t i = 0; i < lv_obj_get_child_count(stage); i++) {
		lv_obj_t *c = lv_obj_get_child(stage, (int32_t)i);

		if (lv_obj_is_hidden(c))
			continue;
		if (tr_for(c) || (lv_obj_check_type(c, &lv_image_class) && n == 2))
			return false;
		if (lv_obj_check_type(c, &lv_image_class))
			x[n++] = lv_obj_get_x(c);
	}
	if (n == 2 && x[0] > x[1]) {
		int32_t left = x[1];

		x[1] = x[0];
		x[0] = left;
	}
	return n == 2;
}

static void print_lvgl_memory(const char *when)
{
	lv_mem_monitor_t mon;

	lv_mem_monitor(&mon);
	printf("lvgl memory %s: %u bytes used, at most %u so far\n", when,
	       (unsigned int)(mon.total_size - mon.free_size), (unsigned int)mon.max_used);
}

/*
 * Half way back from hello0's second page, the finger held: the two pages half the screen
 * each, what LVGL holds then, and how long a frame of the drag takes, as the gui renders it
 */
static void check_half(void)
{
	lv_obj_t *home = root_host(root_index());
	int32_t x[2] = { 0 };
	uint32_t t0;

	drag(4, H / 2, W / 2, 8);
	CHECK(tr_busy());
	/* The second page goes out to the right, hello0's home page comes in from the left */
	CHECK(pictures(home, x));
	CHECK(x[0] >= -W / 2 - 1 && x[0] <= -W / 2 + 1);
	CHECK(x[1] >= W / 2 - 1 && x[1] <= W / 2 + 1);
	print_lvgl_memory("half way through a slide");
	t0 = osal_time_ms();
	for (int i = 0; i < 20; i++) {
		finger(0, 4 + W / 2 + (i & 1), H / 2, true);
		lv_refr_now(NULL);
	}
	printf("a frame of a drag: %u.%u ms\n", (unsigned int)(osal_time_ms() - t0) / 20,
	       (unsigned int)(osal_time_ms() - t0) % 20 * 10 / 20);
}

static void runner(void *arg)
{
	struct dc_power_battery b = { .percent = 86, .millivolts = 3950 };
	char text[16];
	int ms;

	(void)arg;
	lv_init();
	lv_tick_set_cb(osal_time_ms);
	lv_delay_set_cb(osal_sleep_ms);
	CHECK(gui_init(display_create()) == 0);
	s_finger = lv_indev_create();
	lv_indev_set_type(s_finger, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(s_finger, read_finger);
	lv_indev_set_mode(s_finger, LV_INDEV_MODE_EVENT);
	CHECK(rtm_init() == RTM_OK);
	CHECK(dc_publish(&dc_power_battery, &b, sizeof(b)) == DC_OK);
	set_time(10, 9);

	/* Booted as the firmware is */
	CHECK(am_init(apps_catalog()->items, apps_catalog()->count) == 0);
	for (size_t i = 0; i < N; i++)
		CHECK(am_state(am_find(s_strip[i])) == AM_REGISTERED);
	CHECK(pm_init() == 0);
	CHECK(layer_init() == 0);
	CHECK(face_init() == 0);
	for (int i = 0; i < 500 && !gui_face_boot_ready(); i++)
		osal_sleep_ms(2);
	CHECK(gui_face_boot_ready());
	CHECK(nav_start(s_places, N + 1, 0) == 0);
	gui_face_boot_release();
	settle();
	check_wm(NULL, 0, "root");
	CHECK(until_shown("10:09") == 0);
	print_lvgl_memory("at boot");
#ifdef CONFIG_JANUS_LIFECYCLE_TEST
	{
		int rc;
		do {
			rc = lifecycle_step();
			osal_sleep_ms(2);
			gui_step();
		} while (!rc);
		CHECK(rc > 0);
		printf("%d failure(s)\n", s_failures);
		exit(s_failures ? 1 : 0);
	}
#endif

	/* To hello0, and a tap: the gui publishes it, the app counts it, the gui shows it */
	swipe(-1);
	check_wm("hello0", 0, "root");
	CHECK(until_shown("hello0") == 0);
	CHECK(until_shown("battery 86%") == 0);
	tap("tap");
	ms = until_shown("tapped 1");
	printf("tapped 1 after %d ms\n", ms);
	CHECK(ms >= 0);

	/* hello1 counts its own taps; meanwhile a minute goes by, the watch face's page gone */
	swipe(-1);
	check_wm("hello1", 0, "root");
	CHECK(root_host(0) == NULL);
	set_time(10, 10);
	CHECK(until_shown("tapped 0") >= 0);
	for (int n = 1; n <= 2; n++) {
		tap("tap");
		snprintf(text, sizeof(text), "tapped %d", n);
		CHECK(until_shown(text) >= 0);
	}

	/* Back to hello0: its count is still there, and goes on */
	swipe(1);
	check_wm("hello0", 0, "root");
	CHECK(until_shown("tapped 1") == 0);
	tap("tap");
	CHECK(until_shown("tapped 2") >= 0);

	/* The watch face, built again, has the time it is now */
	swipe(1);
	check_wm(NULL, 0, "root");
	CHECK(until_shown("10:10") == 0);
	CHECK(!shown("10:09"));

	/* hello0's second page, which has the same count; then back from the left edge */
	swipe(-1);
	tap("next");
	settle();
	check_wm("hello0", 1, "app");
	CHECK(until_shown("second page") == 0);
	CHECK(until_shown("tapped 2") == 0);
	check_half();
	finger(25, 4 + W / 2, H / 2, false);
	settle();
	check_wm("hello0", 0, "root");
	CHECK(until_shown("Hello World") == 0);
	CHECK(!shown("second page"));

	CHECK(am_activate(NULL) == 0);
	am_trim(0);
	for (int i = 0; i < 1000 && am_state(am_find("hello0")) != AM_REGISTERED; i++) {
		osal_sleep_ms(1);
		am_collect();
	}
	CHECK(am_state(am_find("hello0")) == AM_REGISTERED);
	CHECK(am_activate(am_find("hello0")) == 0);
	CHECK(until_shown("tapped 0") >= 0);
	tap("tap");
	CHECK(until_shown("tapped 1") >= 0);
	print_lvgl_memory("at the end");
	printf("%d failure(s)\n", s_failures);
	exit(s_failures == 0 ? 0 : 1);
}

int main(void)
{
	size_t n;
	const struct dc_topic **table;

	osal_kernel_init();
#ifdef CONFIG_JANUS_LIFECYCLE_TEST
	if (lifecycle_register())
		return 1;
#endif
	table = apps_topic_table(&n);
	if (!table || dc_init(table, n) != DC_OK) {
		printf("cannot start the data center\n");
		return 1;
	}
	if (osal_thread_create("gui", runner, NULL, STACK_SIZE, GUI_PRIO) == NULL) {
		printf("cannot create the gui thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
