// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The switches of JBM's tests, see test_switch.h.
 */
#include "jbm/guard/test_switch.h"

#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

bool test_takeover_allowed(void)
{
	return !IS_ENABLED(CONFIG_JBM_TEST_NO_TAKEOVER);
}

bool test_charger_as_found(void)
{
	return IS_ENABLED(CONFIG_JBM_TEST_CHARGER_AS_FOUND);
}

bool test_touch_unseen(void)
{
	return IS_ENABLED(CONFIG_JBM_TEST_TOUCH_UNSEEN);
}

bool test_stall_start(void)
{
	return IS_ENABLED(CONFIG_JBM_TEST_STALL);
}

void test_end_early(void)
{
	if (IS_ENABLED(CONFIG_JBM_TEST_EARLY_FAULT))
		__builtin_trap();
	if (IS_ENABLED(CONFIG_JBM_TEST_EARLY_SPIN)) {
		(void)irq_lock();
		for (;;)
			arch_nop();
	}
}
