// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The count of JBM's starts and the way back, see fallback.h. The count is the boot state's from0
 * field: one more as each start begins, whoever's the watch is, cleared where the web page has
 * been let in or JBM leaves for what it starts.
 */
#include "jbm/start/fallback.h"
#include "start_internal.h"

#include "jbm/guard/restart.h"
#include "jbm/guard/test_switch.h"

#include "boot/state.h"
#include "osal/osal.h"

#include <zephyr/devicetree.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>

#include <errno.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/* Only a board with the boot state has a count to fail: one without, as mps2, says nothing */
#define HAS_STATE DT_NODE_EXISTS(DT_NODELABEL(boot_state))

/* This start, as count_start() counted it: 0 not counted */
static int s_counted;
/*
 * What count_start() found, for say_start() to log: the count's error, and the way back's, why
 * it did not go back; 0 for none
 */
static int s_count_rc, s_back_rc;
static const char *s_back_why;

/*
 * Each start of JBM counted, as soon as the retained memory is up and before anything that may
 * hang; past the limit, the way back (early_back()), which restarts the watch if it can. Nothing
 * logged this early would be seen: the logger starts its backends in POST_KERNEL
 */
static int count_start(void)
{
	s_counted = boot_state_count_start();
	if (s_counted < 0) {
		s_count_rc = s_counted;
		s_counted = 0;
		return 0;
	}
	if (s_counted > CONFIG_JBM_START_LIMIT)
		s_back_rc = early_back(&s_back_why);
	else
		test_end_early();
	return 0;
}

SYS_INIT(count_start, PRE_KERNEL_1, CONFIG_JBM_START_COUNT_INIT_PRIORITY);

#ifdef CONFIG_LOG
BUILD_ASSERT(CONFIG_LOG_CORE_INIT_PRIORITY < 1, "say_start() logs once the logger is up");
#endif

/* What count_start() found, said as soon as it can be, ahead of every driver that may hang */
static int say_start(void)
{
	if (s_count_rc != 0 && HAS_STATE)
		LOG_ERR("the start not counted (%d)", s_count_rc);
	if (s_counted > 0)
		LOG_INF("start %d of JBM not yet up", s_counted);
	if (s_back_rc != 0)
		LOG_ERR("JBM did not come up %d times in a row, nothing written: %s (%d)",
			CONFIG_JBM_START_LIMIT, s_back_why, s_back_rc);
	return 0;
}

SYS_INIT(say_start, POST_KERNEL, 1);

const char *fallback_not_back(void)
{
	return s_back_rc != 0 ? s_back_why : NULL;
}

void fallback_not_a_start(void)
{
	struct boot_state bs;

	if (s_counted <= 0)
		return;
	s_counted = 0;
	if (boot_state_get(&bs) != 0)
		return;
	if (bs.from0 > 0)
		bs.from0--;
	if (boot_state_set(&bs) != 0)
		LOG_ERR("the boot state does not write");
}

/* The count written as cleared, rc: said, why, and this start none that can fail any more */
static void cleared(int rc, const char *why)
{
	if (rc == 0 && s_counted > 0)
		LOG_INF("%s: the count of starts cleared", why);
	else if (rc != 0 && HAS_STATE)
		LOG_ERR("%s: the count of starts not cleared (%d)", why, rc);
	s_counted = 0;
}

void fallback_clear(const char *why)
{
	cleared(boot_state_set_from0(0), why);
}

void fallback_client(bool only_backed_up)
{
	cleared(boot_state_clear_from0(only_backed_up), "a client is allowed");
}

bool fallback_stays(bool only_backed_up)
{
	struct boot_state bs;

	if (boot_state_get(&bs) != 0 || !bs.stay)
		return false;
	if (only_backed_up)
		return true;
	LOG_INF("JBM stayed here, and installs on this watch: it waits for its time only");
	bs.stay = false;
	if (boot_state_set(&bs) != 0)
		LOG_ERR("the boot state does not write");
	return false;
}

void fallback_restart(const char *why)
{
	LOG_ERR("%s: this start counts as one that failed, restarting", why);
	power_restart();
}

void fallback_alone(const char *why)
{
	LOG_ERR("%s: this start counts as one that failed, restarting in %d s", why,
		CONFIG_JBM_ALONE_RESTART_S);
	for (int s = 0; s < CONFIG_JBM_ALONE_RESTART_S; s++) {
		osal_sleep_ms(1000);
		osal_wdog_feed();
	}
	power_restart();
}
