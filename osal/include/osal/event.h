/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: event flags.
 */
#ifndef OSAL_EVENT_H
#define OSAL_EVENT_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The bits an event flags object holds: the low 24, which every supported RTOS provides. */
#define OSAL_EVENT_MASK 0x00FFFFFFu
/** osal_event_wait() flag: wait until every requested bit is set, instead of any of them. */
#define OSAL_EVENT_ALL (1u << 0)
/** osal_event_wait() flag: clear the bits that satisfied the wait before returning. */
#define OSAL_EVENT_CLEAR (1u << 1)

/**
 * @brief Create an event flags object, with every bit clear.
 *
 * @return The handle, or NULL if memory runs out.
 */
osal_event_t osal_event_create(void);

/**
 * @brief Delete an event flags object.
 *
 * @param e The object. NULL is ignored.
 */
void osal_event_delete(osal_event_t e);

/**
 * @brief Set bits.
 *
 * Callable from interrupts. Every waiter whose condition is now met wakes, even when several
 * wait for the same bit with #OSAL_EVENT_CLEAR; the bits they asked to clear are cleared once
 * all of them have been woken. A woken waiter of higher priority than the caller runs before
 * this call returns.
 *
 * @param e    The object.
 * @param bits Bits to set. 0 does nothing.
 * @retval OSAL_OK     The bits are set.
 * @retval OSAL_EINVAL @p e is NULL, or @p bits has bits outside #OSAL_EVENT_MASK.
 */
int osal_event_set(osal_event_t e, uint32_t bits);

/**
 * @brief Clear bits.
 *
 * Callable from interrupts.
 *
 * @param e    The object.
 * @param bits Bits to clear. 0 does nothing.
 * @retval OSAL_OK     The bits are clear.
 * @retval OSAL_EINVAL @p e is NULL, or @p bits has bits outside #OSAL_EVENT_MASK.
 */
int osal_event_clear(osal_event_t e, uint32_t bits);

/**
 * @brief Wait until any, or all, of some bits are set.
 *
 * Not callable from interrupts.
 *
 * @param e          The object.
 * @param bits       Bits to wait for, not 0.
 * @param flags      0 to wait for any of @p bits, or #OSAL_EVENT_ALL for all of them; may add
 *                   #OSAL_EVENT_CLEAR.
 * @param timeout_ms How long to wait.
 * @param matched    Receives the bits of @p bits that were set when the wait was met, before
 *                   they are cleared. Written only on success; may be NULL.
 * @retval OSAL_OK       The condition was met.
 * @retval OSAL_ETIMEOUT The condition was still not met when the timeout expired.
 * @retval OSAL_EINVAL   @p e is NULL, @p bits is 0 or has bits outside #OSAL_EVENT_MASK,
 *                       @p flags has unknown flags, or the call was made from an interrupt.
 */
int osal_event_wait(osal_event_t e, uint32_t bits, uint32_t flags, uint32_t timeout_ms,
		    uint32_t *matched);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_EVENT_H */
