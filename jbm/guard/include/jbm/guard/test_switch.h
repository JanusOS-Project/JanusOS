/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief JBM test switches selected through Kconfig.
 */
#ifndef JBM_TEST_SWITCH_H
#define JBM_TEST_SWITCH_H

#include <stdbool.h>

/**
 * @brief Whether JBM may take over the watch (CONFIG_JBM_TEST_NO_TAKEOVER).
 *
 * @return true if it may.
 */
bool test_takeover_allowed(void);

/**
 * @brief Whether the charger is left as it was found on every watch, as on one JBM does not know
 * (CONFIG_JBM_TEST_CHARGER_AS_FOUND).
 *
 * @return true if it is never set up.
 */
bool test_charger_as_found(void);

/**
 * @brief Whether the touch panel is started with no screen up too (CONFIG_JBM_TEST_TOUCH_UNSEEN).
 *
 * @return true if it is.
 */
bool test_touch_unseen(void);

/**
 * @brief Whether to stall during startup (CONFIG_JBM_TEST_STALL).
 *
 * @return true to hang.
 */
bool test_stall_start(void);

/**
 * @brief End this start here, by a fatal fault (CONFIG_JBM_TEST_EARLY_FAULT) or by spinning with
 * interrupts locked (CONFIG_JBM_TEST_EARLY_SPIN); without either, return. For PRE_KERNEL_1.
 */
void test_end_early(void);

#endif /* JBM_TEST_SWITCH_H */
