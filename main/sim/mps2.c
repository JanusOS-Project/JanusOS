// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JanusOS on QEMU's Cortex-M33 (mps2/an521/cpu0). The console is UART0; the screen is the
 * host's screen bridge, see screen.c. The keys, the crown and the screen that goes dark are the
 * default port's, as on the watch (ports/port_default.c). Fake services stand in for the real ones,
 * see ports/sim/.
 */
#include "port.h"

#include "clock.h"
#include "fake_data.h"
#include "screen.h"
#include "gui/gui.h"
#include "osal/osal.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <stdio.h>

LOG_MODULE_DECLARE(port, CONFIG_JANUS_PORT_LOG_LEVEL);

/* How long the gui loop sleeps at most, so that input from the bridge is read promptly */
#define GUI_MAX_SLEEP_MS 5

/* The threads' names, each after a space, * after the one running, as far as they fit */
struct threads {
	char line[160];
	size_t len;
};

static void add_thread(const char *name, bool is_current, void *user)
{
	struct threads *t = user;
	int n = snprintf(t->line + t->len, sizeof(t->line) - t->len, " %s%s", name,
			 is_current ? "*" : "");

	if (n > 0)
		t->len = MIN(t->len + (size_t)n, sizeof(t->line) - 1);
}

int port_init(void)
{
	LOG_INF("JanusOS on %s, mps2", osal_kernel_name());
	if (fake_data_start() != 0) {
		LOG_ERR("cannot start the fake services");
		return 1;
	}
	return 0;
}

/*
 * The GUI of a dark screen sleeps until an interrupt or a delivery wakes it (gui_run()). What the
 * bridge sends is neither, so a timer wakes it to look, as often as one that is lit does by itself.
 */
static void look_again(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	gui_wake();
}

static K_TIMER_DEFINE(s_look, look_again, NULL);

/*
 * After the bridge's lines, so that a step starts in the turn that reads its command.
 *
 * While the clock is held and not stepping, the GUI thread does nothing but read the bridge's
 * lines and run their commands: no gui_step() or wm_poll() runs until one of them steps or runs
 * the clock. A step holds the clock again as it ends, after its frame, and the loop takes over in
 * the same turn. Deferred work, service deliveries and drawing then wait for the next step, so
 * what follows a hold does not depend on how many loop turns the commands' UART bytes took. This
 * pause of the GUI thread is intended: it is QEMU test tooling, not product code, and is bounded
 * by the script's "x clock run" or "x clock step" and by the CTest's timeout. The watchdog is fed
 * meanwhile.
 */
static void poll_screen(void)
{
	screen_poll();
	sim_clock_poll();
	while (sim_clock_held()) {
		osal_wdog_feed();
		osal_sleep_ms(1);
		screen_poll();
		sim_clock_poll();
	}
	port_input_poll();
	if (screen_dark())
		k_timer_start(&s_look, K_MSEC(GUI_MAX_SLEEP_MS), K_NO_WAIT);
}

int port_gui(void)
{
	struct threads threads = { .len = 0 };
	lv_display_t *disp;

	/* LVGL's tick from the test clock, before the screen's timers take their first tick */
	sim_clock_start();
	disp = screen_create();
	sim_clock_pointer();
	main_ui_start(disp);
	port_input_start(disp);
	/* Every picture a script takes is of a lit screen, unless it asks for a dark one */
	port_input_stay_lit(true);

	/* For the qemu_hello test: the UI runs in the gui thread */
	osal_thread_foreach(add_thread, &threads);
	LOG_INF("threads:%s", threads.line);

	main_gui_loop(poll_screen, GUI_MAX_SLEEP_MS);
	return 0;
}
