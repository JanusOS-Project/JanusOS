// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JanusOS, the same on every board: main() brings up osal, the catalog of launcher destinations,
 * the data center, the board's port and the background services; the "boot" thread starts the
 * runtime, which needs no screen, waits for the services to load the settings, and then starts the
 * "gui" thread, where the UI runs, the only thread that calls LVGL. The gui thread starts the
 * window management and its root, which builds the watch face and its neighbours without starting
 * their threads; or, when /sys is not mounted or the watch face does not load from it, shows the
 * recovery screen. A RAM image has its files on /user instead (ram_image.h). A new JanusOS JBM
 * started on trial confirms itself once the root is up (services/confirm.h). The watchdog resets a
 * JanusOS whose threads stop checking in (osal/wdog.h), the gui thread's at every turn, and the log
 * RAM keeps the log, and a crash or hang, for the next program (logram/logram.h). What a board does
 * differently is up to its port, see ports/port.h.
 */
#include "../tests/support/lifecycle.h"
#include "janus_version.h"

#include "apps/apps.h"
#include "boot/version.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "logram/logram.h"
#ifdef CONFIG_JANUS_POWER_MONITOR
#include "trace/power.h"
#include "trace/usage.h"
#include <zephyr/drivers/hwinfo.h>
#endif
#include "trace/record.h"
#include "gui/compositor.h"
#include "gui/gui.h"
#include "gui/face.h"
#include "gui/preload.h"
#include "lvgl.h"
#include "osal/osal.h"
#include "port.h"
#include "profile.h"
#include "ram_image.h"
#include "screen_state.h"
#include "screen/pointer.h"
#ifdef CONFIG_JANUS_EPIC_DRAW
#include "screen/epic.h"
#endif
#include "runtime/app.h"
#include "services/confirm.h"
#include "services/services.h"
#include "wm/face.h"
#include "wm/wm.h"

#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <stddef.h>
#include <string.h>

LOG_MODULE_REGISTER(main, CONFIG_JANUS_MAIN_LOG_LEVEL);

/* Else JBM does not find it in the image it installs (boot/version.h) */
BUILD_ASSERT(sizeof(JANUS_VERSION_FULL) - 1 <= BOOT_VERSION_LEN, "JanusOS's version is too long");

#define GUI_THREAD_STACK_SIZE (16 * 1024)
#define GUI_THREAD_PRIORITY   16
/*
 * The boot thread only starts the runtime, waits for the settings and makes the gui thread, then
 * ends. Below the gui, as nothing it does is urgent: the gui thread, once made, runs before it
 * ends. The storage thread it waits for runs at the same priority, but the boot thread blocks.
 */
#define BOOT_THREAD_STACK_SIZE 2048
#define BOOT_THREAD_PRIORITY   24

/* The root's strip, left to right, kept for good as wm_start() requires */
static struct root_entry *root_strip;
static size_t root_places;

static bool interactive;

/*
 * A line for the log if the heap has been fuller than at the last one: what a report of a slow or
 * an empty page is held against
 */
static void log_heap(void)
{
	static size_t most;
	struct osal_heap_stats heap;

	if (osal_heap_stats(&heap) != OSAL_OK || heap.max_used <= most)
		return;
	most = heap.max_used;
	LOG_INF("heap: %zu of %zu bytes free, %zu at least since the start", heap.size - heap.used,
		heap.size, heap.size - most);
}

/* Report panel transitions to the power service. */
void main_screen_state(enum dc_screen_state state)
{
	const struct dc_system_screen sc = { .state = state };

	/* As the panel goes off the watch is awake as it is, and what it was used for is over */
	if (interactive && state == DC_SCREEN_OFF)
		log_heap();
	interactive = state == DC_SCREEN_ON;
	record_panel(interactive);
	gui_set_dark(!interactive);
	if (interactive)
		gui_face_refresh_clock();
	dc_publish(&dc_system_screen, &sc, sizeof(sc));
}

/* After the root's first frame: JanusOS is up (services/confirm.h), and the glyphs of the pages
 * to come may be read */
static void first_frame(void *user)
{
	(void)user;
	confirm_ui_up();
	gui_preload_ahead();
}

static bool root_ready;

static void start_root(void *owner)
{
	switch (wm_start(root_strip, root_places)) {
	case WM_STARTING:
		if (!gui_schedule(start_root, owner, true))
			return;
		gui_face_boot_release();
		port_exit(1);
		return;
	case WM_STARTED:
		root_ready = true;
		break;
	case WM_ROOT_FAILED:
		/*
		 * /sys is mounted but the root does not start, most likely as the watch face's page
		 * does not load from it, an image of /sys that does not go with the firmware: the
		 * same screen, so that the watch does not stop there
		 */
		gui_recovery_show(GUI_RECOVERY_NO_FACE);
		return;
	default:
		port_exit(1);
		return;
	}
	/* Only a JanusOS that shows its root confirms itself, never the recovery screen */
	if (gui_after_frame(first_frame, NULL) != 0)
		LOG_ERR("cannot wait for the first frame, not confirming");
}

#ifndef CONFIG_JANUS_LIFECYCLE_TEST
/*
 * The firmware's catalog of launcher destinations, once, before the data center's topic table,
 * which lists its destinations' topics: the applications of apps_builtin, then window
 * management's system surfaces. Its order is the launcher's. Kept for good, as apps_register()
 * requires.
 */
static int register_catalog(void)
{
	size_t nsys = 0;
	const struct apps_desc *const *sys = wm_system_surfaces(&nsys);
	const size_t n = apps_builtin_count + nsys;
	const struct apps_desc **items = osal_malloc(n * sizeof(*items));

	if (items == NULL)
		return -1;
	memcpy(items, apps_builtin, apps_builtin_count * sizeof(*items));
	memcpy(items + apps_builtin_count, sys, nsys * sizeof(*items));
	if (apps_register(items, n) != 0) {
		osal_free(items);
		return -1;
	}
	return 0;
}
#endif

/*
 * The strip of the registered catalog: the watch face, a system page, and right of it each
 * destination that has a page for the strip, in the catalog's order. A system surface has none
 * (APP_NO_ROOT), nor has an application that is in the launcher only.
 */
static int make_strip(void)
{
	const struct apps_catalog *catalog = apps_catalog();

	root_strip = osal_malloc((catalog->count + 1) * sizeof(*root_strip));
	if (root_strip == NULL)
		return -1;
	root_strip[root_places++] = (struct root_entry)ROOT_SYS(&face_page);
	for (size_t i = 0; i < catalog->count; i++) {
		if (apps_resolve(catalog->items[i], 1) != NULL)
			root_strip[root_places++] =
				(struct root_entry)ROOT_APP(catalog->items[i]->name);
	}
	return 0;
}

void main_ui_start(lv_display_t *disp)
{
	if (gui_init(disp) != 0) {
		LOG_ERR("cannot start the gui");
		port_exit(1);
	}
	profile_start(disp);
	gui_pointer_wake(gui_input_ready);
	main_screen_state(DC_SCREEN_ON);
	/*
	 * Without /sys there are no pages, fonts or images, but on a RAM image's /user: the root
	 * would show nothing
	 */
	if (!gui_sys_mounted() && !ram_image_ready()) {
		gui_recovery_show(GUI_RECOVERY_NO_SYS);
		return;
	}
	start_root(&root_ready);
}

static void (*s_port_poll)(void);

/* Every turn of the gui thread's loop: the UI going on is what keeps the watchdog fed */
static void gui_poll(void)
{
	osal_wdog_feed();
	if (interactive && root_ready) {
#ifdef CONFIG_JANUS_LIFECYCLE_TEST
		if (lifecycle_step())
#endif
			wm_poll();
	}
	if (s_port_poll)
		s_port_poll();
#ifdef CONFIG_JANUS_LAUNCHER_REPLAY
	extern void launcher_replay(void);
	if (root_ready)
		launcher_replay();
#endif
#ifdef JANUS_TEST_RAM_HAPTICS
	/* The watch motor timing test runs lit or dark (main/CMakeLists.txt) */
	extern void haptics_replay(void);
	if (root_ready)
		haptics_replay();
#endif
#ifdef JANUS_TEST_RAM_STEPS
	/* The watch test JANUS_TEST_RAM_STEPS names, lit or dark, as its steps expect the panel */
	extern void watch_steps_poll(void);
	if (root_ready)
		watch_steps_poll();
#endif
#ifdef CONFIG_JANUS_EPIC_DRAW_TEST
	extern void epic_draw_test(void);
	epic_draw_test();
#endif
#ifdef CONFIG_JANUS_EPIC_BENCHMARK
	extern bool epic_matrix_traffic(void);
	if (epic_matrix_traffic())
		lv_obj_invalidate(lv_screen_active());
#endif
}

void main_gui_loop(void (*poll)(void), uint32_t max_sleep_ms)
{
	s_port_poll = poll;
	gui_run(gui_poll, max_sleep_ms);
}

uint32_t main_gui_step(void)
{
	if (interactive)
		wm_poll();
	return gui_step();
}

#ifdef CONFIG_JANUS_EPIC_DRAW
/* Scenes are composed in the blitter's memory, which copies what is ready meanwhile */
static const struct gui_bands bands = {
	.open = epic_bands_open,
	.copy = epic_band_copy,
	.wait = epic_band_wait,
	.dim = epic_band_dim,
};
#endif

static void gui_thread_entry(void *param)
{
	(void)param;
	/* The ports' tests check that this comes after the services' "ready" */
	LOG_INF("gui: started at %u ms", (unsigned int)osal_time_ms());
	(void)osal_wdog_watch();
	lv_init();
#ifdef CONFIG_JANUS_EPIC_DRAW
	epic_draw_init();
	gui_scene_bands(&bands);
#endif
	lv_tick_set_cb(osal_time_ms);
	lv_delay_set_cb(osal_sleep_ms);
	port_exit(port_gui());
}

/*
 * The runtime first, whether or not there will be a screen; the gui thread then starts the apps
 * once the gui is up. A thread of osal's, as rtm_init() may not run on Zephyr's main thread.
 * The UI waits for the settings, so that its first frame has them; past the wait it starts with
 * the defaults, which services_wait_ready() has published and said so.
 */
static void boot_thread_entry(void *param)
{
	(void)param;
	/* A boot that hangs before the gui thread is watched resets the board as well */
	(void)osal_wdog_watch();
	if (rtm_init() != RTM_OK) {
		LOG_ERR("cannot start the runtime");
		port_exit(1);
		return;
	}
	/* Before the gui thread, which tells the confirmation it is up */
	confirm_start();
	services_wait_ready(CONFIG_JANUS_SVC_BOOT_WAIT_MS);
	(void)gui_face_prepare_settings();
	if (osal_thread_create("gui", gui_thread_entry, NULL, GUI_THREAD_STACK_SIZE,
			       GUI_THREAD_PRIORITY) == NULL) {
		LOG_ERR("cannot create the gui thread");
		port_exit(1);
	}
}

int main(void)
{
	const struct dc_topic **table;
	size_t count = 0;
#ifdef CONFIG_JANUS_POWER_MONITOR
	uint32_t cause = 0;
	bool valid = false;

#ifdef CONFIG_HWINFO
	valid = hwinfo_get_reset_cause(&cause) == 0;
#endif
#endif

	/*
	 * First: a hang anywhere from here on resets the board, which JBM counts; the
	 * boot loader stops the watchdog before it starts JBM, so nothing resets
	 * a JanusOS that hangs unless JanusOS starts a watchdog itself
	 */
	if (osal_wdog_start() != OSAL_OK)
		LOG_ERR("no watchdog");
	logram_start("JanusOS " JANUS_VERSION_FULL);
	osal_kernel_init();
#ifdef CONFIG_JANUS_POWER_MONITOR
	usage_build(JANUS_VERSION_FULL);
	pmon_begin(logram_session(), cause, valid);
#endif
	LOG_INF("JanusOS %s", JANUS_VERSION_FULL);
	if (IS_ENABLED(CONFIG_JANUS_BENCH_SUPPLY))
		LOG_WRN("built for a bench supply: taken as on the charger");
/*
	 * Before the scheduler starts, like the boot thread below: nothing here blocks, and the
	 * port may publish to topics nobody subscribes to yet.
	 */
#ifdef CONFIG_JANUS_LIFECYCLE_TEST
	if (lifecycle_register())
		return 1;
#else
	if (register_catalog() != 0) {
		LOG_ERR("cannot register the catalog");
		port_exit(1);
		return 1;
	}
#endif
	if (make_strip() != 0) {
		LOG_ERR("no memory for the root's strip");
		port_exit(1);
		return 1;
	}
	table = apps_topic_table(&count);
	if (table == NULL || dc_init(table, count) != DC_OK) {
		LOG_ERR("cannot start the data center");
		port_exit(1);
		return 1;
	}
	if (port_init() != 0) {
		port_exit(1);
		return 1;
	}
	/*
	 * After the port, whose fake chips are then ready for the services' first reads; before
	 * the boot thread, so that the commands have their handlers once the UI is up
	 */
	ram_image_start();
	if (services_start(confirm_boot()) != 0) {
		LOG_ERR("cannot start the services");
		port_exit(1);
		return 1;
	}
	if (osal_thread_create("boot", boot_thread_entry, NULL, BOOT_THREAD_STACK_SIZE,
			       BOOT_THREAD_PRIORITY) == NULL) {
		LOG_ERR("cannot create the boot thread");
		port_exit(1);
		return 1;
	}
	osal_kernel_start();
	return 0;
}
