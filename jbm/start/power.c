// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's power as JBM starts and ends, see power.h; what start_power_on() does (start.h); and
 * on which watch the charger is set up (start_internal.h).
 */
#include "jbm/start/power.h"
#include "jbm/start/start.h"
#include "start_internal.h"

#include "jbm/start/fallback.h"
#include "jbm/start/keys.h"
#include "jbm/front/screen_power.h"
#include "jbm/jobs/takeover.h"
#include "jbm/watch/model.h"
#include "jbm/guard/battery.h"
#include "jbm/guard/region.h"
#include "jbm/guard/restart.h"
#include "jbm/guard/test_switch.h"

#include "logram/logram.h"
#include "osal/osal.h"
#include "port.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/haptics.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/sys/poweroff.h>

#include <errno.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/* How long powering off waits for a hand to let go of the crown */
#define CROWN_LET_GO_MS 5000

/* For device_init() only: the charger is deferred where JBM may not know the watch */
static const struct device *const s_charger = DEVICE_DT_GET(DT_ALIAS(charger0));
void power_turn_off(void)
{
	const struct device *disp = NULL;
	uint32_t since = k_uptime_get_32();

	if (IS_ENABLED(CONFIG_JBM_TEST_NO_POWER_OFF)) {
		LOG_WRN("power off: built not to, restarting instead");
		power_restart();
	}
#if DT_HAS_CHOSEN(zephyr_display)
	/* The screen dark until the power goes, if it came up: not brought up for that */
	if (screen_power_on())
		disp = port_display();
#endif
	if (disp != NULL)
		(void)display_blanking_on(disp);
	/* The crown's pin wakes the watch: a hand still on it would turn it on again */
	while (keys_crown() && k_uptime_get_32() - since < CROWN_LET_GO_MS) {
		k_msleep(10);
		osal_wdog_feed();
	}
	LOG_PANIC();
	sys_poweroff();
}

/* What JBM made of the charger in this start */
static enum {
	CHARGER_AS_FOUND, /* not one register written */
	CHARGER_TRIED, /* its setup failed on the way */
	CHARGER_SET_UP
} s_charger_is;

/*
 * The charger set up, on a watch that is JBM's to set it up on: true if this call did it, which
 * leaves its current at 8 mA. The start goes on without
 */
static bool charger_set_up(void)
{
	int rc;

	if (test_charger_as_found() || s_charger_is == CHARGER_SET_UP)
		return false;
	rc = power_charger_set_up();
	s_charger_is = rc == 0 ? CHARGER_SET_UP : CHARGER_TRIED;
	if (rc != 0)
		LOG_WRN("the charger is not set up (%d)", rc);
	return rc == 0;
}

void charger_if_taken_over(void)
{
	if (takeover_certain_raw())
		(void)charger_set_up();
}

void charger_if_known(bool known, const char *why)
{
	if (known && charger_set_up())
		power_screen_again();
	if (s_charger_is == CHARGER_AS_FOUND)
		LOG_INF("the charger is left as it was found: %s",
			test_charger_as_found() ? "a build that leaves every charger so" : why);
}

/*
 * After a power-off: on once the crown is held, or on the charger; off again else, the crown
 * let go or the charger's interrupt with the charger gone. The hold is not timed: the boot ROM
 * and the second stage have already spent some 3 s loading JBM from the NAND, so a crown still
 * pressed as JBM comes up has been held that long, longer than any press that is not meant to
 * turn the watch on. Which of the two pins woke the watch is not asked: the crown held or the
 * charger there is what keeps it on, whichever woke it. Off again only where may_power_off()
 * says so, on all the same elsewhere, where the charger, deferred to parts_start() below,
 * is not read at all. Any other start (a cold one, a restart, a watchdog's reset) goes on; one
 * the board cannot tell from the power coming on is told by the log RAM, in vibrate().
 */
enum power_start power_on_check(uint32_t cause, bool (*may_power_off)(void))
{
	if (cause & (RESET_SOFTWARE | RESET_WATCHDOG))
		return POWER_START_RESET;
	if (!(cause & RESET_LOW_POWER_WAKE))
		return POWER_START_POWER;
	LOG_INF("started by a wake-up from power-off");
	if (keys_crown()) {
		LOG_INF("the crown held: turning on");
		return POWER_START_CROWN;
	}
	if (!may_power_off()) {
		LOG_INF("not a watch it knows: on all the same");
		return POWER_START_POWER;
	}
	/* Already up where it is not deferred; and JBM's to set up, on a watch it knows */
	(void)device_init(s_charger);
	(void)charger_set_up();
	if (power_charger_online()) {
		LOG_INF("on the charger: turning on");
		return POWER_START_CHARGER;
	}
	/* No start of JBM's: not counted as one that failed */
	fallback_not_a_start();
	LOG_INF("off again");
	power_turn_off();
}

#if DT_NODE_EXISTS(DT_NODELABEL(vibrator))
static const struct device *const s_motor = DEVICE_DT_GET(DT_NODELABEL(vibrator));

static void motor_stop(struct k_work *work)
{
	ARG_UNUSED(work);
	(void)haptics_stop_output(s_motor);
}

static K_WORK_DELAYABLE_DEFINE(s_motor_stop, motor_stop);

/* The devicetree's vibrator run for ms, without waiting for it: 0, or a negative errno */
static int motor_run(unsigned int ms)
{
	int rc;

	if (!device_is_ready(s_motor))
		return -ENODEV;
	rc = haptics_start_output(s_motor);
	if (rc == 0)
		(void)k_work_reschedule(&s_motor_stop, K_MSEC(ms));
	return rc;
}
#else
static int motor_run(unsigned int ms)
{
	ARG_UNUSED(ms);
	return -ENODEV;
}
#endif

void power_vibrate(void)
{
	int rc;

	if (CONFIG_JBM_VIBRATE_MS == 0) {
		LOG_INF("no vibration: built without");
		return;
	}
	LOG_INF("vibrating for %u ms", CONFIG_JBM_VIBRATE_MS);
	rc = motor_run(CONFIG_JBM_VIBRATE_MS);
	if (rc != 0)
		LOG_WRN("the motor does not run (%d)", rc);
}

/*
 * The motor run once as the watch is turned on: by the power
 * coming on, the crown or the charger, not by a restart or the watchdog's reset. A reset of the
 * CPU alone looks to the PMU as the power coming on; the log RAM, which a reset keeps and the
 * power coming on does not, tells it (logram/logram.h).
 */
static void vibrate(enum power_start start)
{
	if (start == POWER_START_POWER && logram_session() > 1)
		start = POWER_START_RESET;
	if (start == POWER_START_RESET) {
		LOG_INF("no vibration: a reset");
		return;
	}
	power_vibrate();
}

/*
 * Whether a wake-up that is not to turn the watch on may turn it off again: on a watch the
 * JBM knows only. On another the crown and the charger may not be where the port reads
 * them, and a watch turned off for that would stay off with nothing to turn it on.
 */
static bool may_power_off(void)
{
	static int known = -1;
	const char *why;

	if (known < 0)
		known = region_init() == 0 && model_installable(model_detect(&why));
	return known;
}

/*
 * The parts the board's JBM build defers (zephyr,deferred-init), on chips and pins another watch
 * may have otherwise, brought up once the start is counted (fallback.h) rather than before main():
 * on a watch JBM does not know, one that hangs as it starts resets the watch, its start one that
 * failed, for main() is watched meanwhile. One that does not come up is gone on without, as one
 * that is missing. Not the displays: the start brings the screen up only when it has something to
 * show, and then the touch panel, which has its supply from it (wake.c). Nor the watchdog the
 * Bluetooth node names (sifli,wdt): it is the LCPU's, whose registers fault while the LPSYS sleeps,
 * and the Bluetooth driver starts it once the LPSYS is awake.
 */
#if DT_HAS_COMPAT_STATUS_OKAY(sifli_sf32lb_mailbox) && \
	DT_NODE_HAS_PROP(DT_COMPAT_GET_ANY_STATUS_OKAY(sifli_sf32lb_mailbox), sifli_wdt)
#define BT_WDT \
	DEVICE_DT_GET(DT_PHANDLE(DT_COMPAT_GET_ANY_STATUS_OKAY(sifli_sf32lb_mailbox), sifli_wdt))
#else
#define BT_WDT NULL
#endif

static void parts_start(void)
{
	bool watched = osal_wdog_watch() == OSAL_OK;

	STRUCT_SECTION_FOREACH(device, dev) {
		int rc;

		if (!(dev->flags & DEVICE_FLAG_INIT_DEFERRED) || DEVICE_API_IS(display, dev) ||
		    dev == start_touch || dev == BT_WDT)
			continue;
		/* Already up after a wake-up by the charger */
		rc = device_init(dev);
		osal_wdog_feed();
		if (rc != 0 && rc != -EALREADY)
			LOG_WRN("%s does not start (%d)", dev->name, rc);
	}
	if (watched)
		osal_wdog_unwatch();
}

void start_power_on(uint32_t cause)
{
	enum power_start start;

	/* From the first: a hand on the menu's keys may let go once the motor runs */
	keys_watch();
	/* A wake-up that is not to turn the watch on, off again before it counts as a start */
	start = power_on_check(cause, may_power_off);
	parts_start();
	vibrate(start);
}
