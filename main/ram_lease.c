// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * CONFIG_JANUS_RAM_TEST_LEASE_S: a RAM image on a watch nobody is near gives it back to JBM by
 * itself, once no client that the watch's user has allowed was there for so long
 * (docs/development/ram-image.md, "Without a hand on the watch"). And so long after its start with
 * one there, if CONFIG_JANUS_RAM_TEST_LIFE_S is set.
 *
 * A timer looks once a second, and the interrupt it looks in restarts the watch: no thread, no
 * work queue and no mutex has a part in it, so that whatever hangs there cannot hold it up. Looked
 * for rather than told, as who would tell may be what hangs. What ends a program that locks the
 * interrupts for good is the watchdog.
 */
#include "boot/state.h"
#include "link/client.h"

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/util.h>

LOG_MODULE_DECLARE(main, CONFIG_JANUS_MAIN_LOG_LEVEL);

/* A client that comes and goes between two looks is not seen */
#define LOOK_MS	 1000
#define LEASE_MS (CONFIG_JANUS_RAM_TEST_LEASE_S * (int64_t)MSEC_PER_SEC)
#define LIFE_MS	 (CONFIG_JANUS_RAM_TEST_LIFE_S * (int64_t)MSEC_PER_SEC)

/* A fault would halt the watch, and the power menu could turn it off for good */
BUILD_ASSERT(IS_ENABLED(CONFIG_RESET_ON_FATAL_ERROR) && !IS_ENABLED(CONFIG_POWEROFF),
	     "a RAM image with a lease only ever restarts");

static void look(struct k_timer *timer)
{
	/* The image's start, or when an allowed client may still have been there */
	static int64_t last;
	int64_t now = k_uptime_get();

	ARG_UNUSED(timer);
	if (LIFE_MS > 0 && now >= LIFE_MS) {
		LOG_WRN("up for %d s, restarting into JBM", CONFIG_JANUS_RAM_TEST_LIFE_S);
		sys_reboot(SYS_REBOOT_COLD);
	}
	if (link_client_trusted())
		last = now + LOOK_MS;
	if (now - last < LEASE_MS)
		return;
	LOG_WRN("no allowed client for %d s, restarting into JBM", CONFIG_JANUS_RAM_TEST_LEASE_S);
	sys_reboot(SYS_REBOOT_COLD);
}

static K_TIMER_DEFINE(s_look, look, NULL);

/* Before every driver but the clock the timer runs on. It fires from POST_KERNEL on */
static int lease_start(void)
{
	k_timer_start(&s_look, K_MSEC(LOOK_MS), K_MSEC(LOOK_MS));
	return 0;
}

BUILD_ASSERT(CONFIG_SYSTEM_CLOCK_INIT_PRIORITY < 1, "the timer needs the system clock");
SYS_INIT(lease_start, PRE_KERNEL_2, 1);

/*
 * JBM's menu asked for now and not as the watch restarts, so that every end of the image finds it
 * asked for: the timer's, a crash's and the watchdog's. Without it JBM starts the JanusOS that is
 * installed, if one is. Nothing else of the boot state changes, nor is anything counted in it.
 */
static int ask_for_jbm(void)
{
	struct boot_state st;
	int rc = boot_state_get(&st);

	if (rc == 0) {
		st.recovery = true;
		rc = boot_state_set(&st);
	}
	if (rc != 0)
		LOG_WRN("JBM's menu not asked for (%d)", rc);
	LOG_INF("restarts after %d s without an allowed client", CONFIG_JANUS_RAM_TEST_LEASE_S);
	if (LIFE_MS > 0)
		LOG_INF("restarts %d s after its start in any case", CONFIG_JANUS_RAM_TEST_LIFE_S);
	return 0;
}

#ifdef CONFIG_RETENTION
BUILD_ASSERT(CONFIG_RETENTION_INIT_PRIORITY < 87, "the boot state is not up yet");
#endif
SYS_INIT(ask_for_jbm, POST_KERNEL, 87);
