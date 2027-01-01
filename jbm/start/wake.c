// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The screen and Bluetooth brought up, for the menu, see start_internal.h.
 */
#include "start_internal.h"

#include "jbm/start/fallback.h"
#include "jbm/start/keys.h"
#include "jbm/start/power.h"
#include "jbm/front/remote.h"
#include "jbm/front/screen_power.h"
#include "jbm/front/ui.h"
#include "jbm/jobs/takeover.h"
#include "jbm/watch/model.h"
#include "jbm/guard/test_switch.h"

#include "boot/version.h"
#include "jbm_version.h"
#include "link/client.h"
#include "link/link.h"
#include "osal/osal.h"
#include "port.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <errno.h>
#include <stdio.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/* What the web page is told of the watch */
static struct dfu_device_info s_info;
BUILD_ASSERT(BOOT_VERSION_NAME + 1 + BOOT_VERSION_LEN < sizeof(s_info.version),
	     "a version as long as one gets is cut short");

/* As screen/screen.c has it: a build may leave the touch panel out, and its driver with it */
#if DT_HAS_CHOSEN(zephyr_touch) && defined(CONFIG_JANUS_SCREEN_TOUCH)
const struct device *const start_touch = DEVICE_DT_GET(DT_CHOSEN(zephyr_touch));
#else
const struct device *const start_touch;
#endif

/*
 * Its driver waits for nothing here: it finds out later whether a controller answers, tries again
 * by itself, and says so once
 */
void touch_start(void)
{
	int rc = device_init(start_touch);

	if (rc == 0)
		LOG_INF("touch panel on");
	else
		LOG_WRN("the touch panel does not start (%d)", rc);
}

bool touch_stop(void)
{
	int rc;

	if (start_touch == NULL || !device_is_ready(start_touch))
		return false;
	rc = device_deinit(start_touch);
	if (rc == 0)
		LOG_INF("touch panel off");
	else
		LOG_WRN("the touch panel does not stop (%d)", rc);
	return rc == 0;
}

/*
 * The screen up, Checking on it, once: true if it came up. Without a screen the gui thread runs
 * all the same, drawing to nowhere (port_default_gui()): JBM's screens are as ever, for
 * the web page to show; but no touch panel, as nobody sees what there is to press.
 */
static bool screen_up(void)
{
	static int up = -1;
	int rc;

	if (up >= 0)
		return up;
	LOG_INF("display on");
	/* The board's display, deferred: the silent start never brings it up */
	rc = port_display() != NULL ? 0 : -ENODEV;
	up = rc == 0;
	if (!up)
		LOG_WRN("no screen (%d), going on without it", rc);
	if (start_touch != NULL && (up || test_touch_unseen()))
		touch_start();
	else if (start_touch != NULL)
		LOG_INF("no screen, the touch panel stays off");
	if (ui_thread_start() != 0)
		up = false;
	power_screen(up);
	osal_wdog_feed();
	session_show(JBM_CHECKING);
	return up;
}

/* From when the page's wait counts: the start of wake(), near enough to the power coming on */
static int64_t s_deadline;
/* Bluetooth started, as link_start() had it */
static bool s_linked;
/* A watch JBM installs nothing on and has not taken over: where it may stay (fallback.h) */
static bool s_only_backed_up;

/* The user is asked about a client. Cleared after link_client_trusted() has the answer */
static volatile bool s_asked;

/* Whether a client may use the watch, on the link's thread: seen, felt, and answered by the keys */
static void on_ask(uint32_t number, uint8_t who, void *user)
{
	ARG_UNUSED(who);
	ARG_UNUSED(user);
	LOG_INF("a client asks, over any screen");
	s_asked = true;
	session_client_ask(number, LINK_CLIENT_MS);
	keys_client(true);
	power_vibrate();
}

static void on_over(bool allowed, void *user)
{
	ARG_UNUSED(allowed);
	ARG_UNUSED(user);
	keys_client(false);
	session_client_over();
	s_asked = false;
}

static const struct link_client_ops s_client = { .ask = on_ask, .over = on_over };

/*
 * The web page connected and allowed by the user, waited for until deadline: the only sign that JBM
 * is up, one someone can ask something of. A client that has only connected may be anybody's, and
 * shows nothing of the screen or the keys. Without it by then, the start counts as one that failed
 * and the watch is restarted at once: the page has had its time, and one that connects later has
 * nothing left waiting for it (fallback.h). A question that is open then is let end first: whoever
 * reads the number is there. JanusOS is read back for the menu meanwhile, if it is to be. Where JBM
 * stays there is no deadline, and the start is counted as one that failed for as long as it waits.
 */
static void wait_for_page(int64_t deadline, bool stays)
{
	if (link_client_trusted())
		return;
	if (stays)
		LOG_INF("waiting for the web page, without an end: a client was allowed here");
	else
		LOG_INF("waiting for the web page, %d s", CONFIG_JBM_PAGE_WAIT_S);
	session_ask_page();
	for (;;) {
		bool asked = s_asked;
		char why[48];

		if (link_client_trusted()) {
			/* Until the menu, or the job gone on with, shows */
			session_show(JBM_CHECKING);
			return;
		}
		if (!stays && !asked && k_uptime_get() >= deadline) {
			snprintf(why, sizeof(why), "no web page in %d s", CONFIG_JBM_PAGE_WAIT_S);
			fallback_restart(why);
		}
		osal_sleep_ms(session_look() ? 1 : 100);
		osal_wdog_feed();
	}
}

void wake_page(void)
{
	if (!s_linked)
		fallback_alone("no Bluetooth");
	wait_for_page(s_deadline, fallback_stays(s_only_backed_up));
	fallback_client(s_only_backed_up);
}

const char *wake(bool menu)
{
	const char *unknown;
	bool plugged, linked;
	enum model m;
	int pct, rc;

	s_deadline = k_uptime_get() + (int64_t)CONFIG_JBM_PAGE_WAIT_S * MSEC_PER_SEC;
	screen_up();
	session_battery(&pct, &plugged);
	m = model_detect(&unknown);
	/* Not before the screen: the model may take seconds to find */
	charger_if_known(model_installable(m), unknown);
	/*
	 * Only where the pins that turn the watch on again are known to be the board's, by the same
	 * two answers as the charger's setup (power.c). Another might stay off until its battery is
	 * flat
	 */
	if (model_installable(m) || takeover_certain_raw())
		session_can_power_off();
	/* The tables read from the chip itself: there may be no flash device */
	s_only_backed_up = !model_installable(m) && !takeover_begun_raw();
	model_device_info(m, &s_info);
	snprintf(s_info.version, sizeof(s_info.version), "Janus Boot Manager %s", JBM_VERSION_FULL);
	s_info.flags = IS_ENABLED(CONFIG_JBM_RAM_LOAD) ? DFU_INFO_RAM_LOAD : 0;
	session_watch(m, &s_info);
	rc = dfu_set_device_info(&s_info);
	if (rc != 0)
		session_fail("Telling the watch's model", rc);
	/*
	 * For the backup as for JanusOS: the web page may connect from now on. The LCPU's start
	 * and the RF's calibration take a second or so; a start that takes much longer hangs, the
	 * watchdog resets the watch, and the start counts as one that failed (fallback.h)
	 */
	osal_wdog_wait(CONFIG_JBM_BT_START_MS);
	link_client_set(&s_client, NULL);
	rc = link_start(session_sink());
	osal_wdog_feed();
	s_linked = linked = rc == 0;
	if (linked)
		/* The web page sees the screen and answers it, as the watch's own buttons do */
		link_remote(&remote_jbm);
	else
		LOG_WRN("Bluetooth does not start (%d)", rc);
	if (test_stall_start()) {
		LOG_WRN("stalling before it is up, as asked");
		for (;;)
			osal_sleep_ms(1000);
	}
	/*
	 * The menu, or an error screen, to come: JBM is up once the web page is connected and
	 * allowed, and only then, the count of starts cleared (fallback.h). A screen that answers
	 * is no sign of one that shows, so it does not stand for the page; with no Bluetooth at all
	 * nothing is left to ask JBM anything, and the start counts as one that failed, the watch
	 * restarted after CONFIG_JBM_ALONE_RESTART_S. With no page by the deadline, the start
	 * counts as one that failed too, and the watch is restarted at once, but where JBM stays.
	 */
	if (menu)
		wake_page();
	if (model_installable(m))
		return NULL;
	LOG_INF("not a watch it knows, nothing is installed");
	session_unknown();
	return unknown;
}
