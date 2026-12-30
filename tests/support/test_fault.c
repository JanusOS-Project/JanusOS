// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JanusOS, or JBM, failing on purpose, CONFIG_JANUS_TEST_FAULT_MS after it starts, for
 * the trial of either on a watch: a crash, which resets the board (CONFIG_RESET_ON_FATAL_ERROR),
 * or a hang with every interrupt off, which the watchdog resets. Only in the builds for that test.
 */
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(fault, CONFIG_JANUS_FAULT_LOG_LEVEL);

/* From the timer's interrupt: nothing of JanusOS's own runs on after it */
static void fail(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	if (IS_ENABLED(CONFIG_JANUS_TEST_FAULT_HANG)) {
		LOG_INF("hanging on purpose");
		(void)irq_lock();
		for (;;)
			arch_nop();
	}
	LOG_INF("crashing on purpose");
	k_panic();
}

static K_TIMER_DEFINE(s_fail, fail, NULL);

static int test_fault_init(void)
{
	k_timer_start(&s_fail, K_MSEC(CONFIG_JANUS_TEST_FAULT_MS), K_NO_WAIT);
	return 0;
}

SYS_INIT(test_fault_init, APPLICATION, 0);
