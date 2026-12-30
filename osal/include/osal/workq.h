/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: work queues.
 */
#ifndef OSAL_WORKQ_H
#define OSAL_WORKQ_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create a work queue and the thread that runs its work.
 *
 * Work items run one at a time on that thread, in the order they became due. Unlike timer
 * callbacks they may block, at the cost of delaying the work behind them. A work queue is never
 * deleted.
 *
 * @param name        Name of the thread, as for osal_thread_create().
 * @param stack_bytes Stack size of the thread in bytes.
 * @param prio        Priority of the thread, below #OSAL_PRIO_COUNT.
 * @return The handle, or NULL if @p stack_bytes is 0, @p prio is out of range or memory runs
 *         out.
 */
osal_workq_t osal_workq_create(const char *name, size_t stack_bytes, osal_prio_t prio);

/**
 * @brief Create a work item, initially idle.
 *
 * @param q   The work queue that runs the item.
 * @param fn  Called on the work queue thread each time the item runs.
 * @param arg Passed to @p fn.
 * @return The handle, or NULL if @p q or @p fn is NULL or memory runs out.
 */
osal_work_t osal_work_create(osal_workq_t q, void (*fn)(void *), void *arg);

/**
 * @brief Delete a work item, cancelling it first.
 *
 * A run that has already started finishes; @p fn may delete its own work item.
 *
 * @param w The work item. NULL is ignored.
 */
void osal_work_delete(osal_work_t w);

/**
 * @brief Run a work item as soon as possible.
 *
 * Callable from interrupts. An item that is already pending runs only once: a scheduled delay
 * is dropped and the item becomes due now. An item submitted while it is running runs again
 * afterwards. If the work queue thread has a higher priority than the caller, the item runs
 * before this call returns.
 *
 * @param w The work item.
 * @retval OSAL_OK     The item is due.
 * @retval OSAL_EINVAL @p w is NULL.
 */
int osal_work_submit(osal_work_t w);

/**
 * @brief Run a work item after a delay.
 *
 * Callable from interrupts. Replaces whatever the item was pending for, so scheduling it again
 * before it runs restarts the delay from now. A delay of 0 is the same as osal_work_submit().
 *
 * @param w        The work item.
 * @param delay_ms Milliseconds from now, below #OSAL_WAIT_FOREVER.
 * @retval OSAL_OK     The item is scheduled.
 * @retval OSAL_EINVAL @p w is NULL or @p delay_ms is #OSAL_WAIT_FOREVER.
 */
int osal_work_schedule(osal_work_t w, uint32_t delay_ms);

/**
 * @brief Cancel a pending run of a work item.
 *
 * Callable from interrupts. A run that has already started is not waited for.
 *
 * @param w The work item.
 * @retval OSAL_OK     The item is not pending any more, including when it was not pending.
 * @retval OSAL_EINVAL @p w is NULL.
 */
int osal_work_cancel(osal_work_t w);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_WORKQ_H */
