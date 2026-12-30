/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: software timers.
 */
#ifndef OSAL_TIMER_H
#define OSAL_TIMER_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create a software timer, initially stopped.
 *
 * Callbacks run in thread context, above every OSAL thread priority, and must not block.
 *
 * @param cb        Called when the timer expires.
 * @param arg       Passed to @p cb.
 * @param period_ms Delay before the first expiry, and between expiries of a periodic timer.
 * @param periodic  true to restart the timer after every expiry, false to fire once.
 * @return The timer handle, or NULL if @p cb is NULL, @p period_ms is 0 or
 *         #OSAL_WAIT_FOREVER, or memory runs out.
 */
osal_timer_t osal_timer_create(void (*cb)(void *), void *arg, uint32_t period_ms, bool periodic);

/**
 * @brief Delete a timer, stopping it first.
 *
 * @param t The timer. NULL is ignored.
 */
void osal_timer_delete(osal_timer_t t);

/**
 * @brief Start a timer.
 *
 * Starting a running timer restarts it from now.
 *
 * @param t The timer.
 * @retval OSAL_OK     The timer is running.
 * @retval OSAL_EINVAL @p t is NULL.
 */
int osal_timer_start(osal_timer_t t);

/**
 * @brief Stop a timer.
 *
 * @param t The timer.
 * @retval OSAL_OK     The timer is stopped, including when it was not running.
 * @retval OSAL_EINVAL @p t is NULL.
 */
int osal_timer_stop(osal_timer_t t);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_TIMER_H */
