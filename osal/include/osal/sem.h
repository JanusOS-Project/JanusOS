/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: counting semaphores.
 */
#ifndef OSAL_SEM_H
#define OSAL_SEM_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create a counting semaphore.
 *
 * @param initial Initial count, at most @p max.
 * @param max     Maximum count, from 1 to 65535.
 * @return The semaphore handle, or NULL if an argument is out of range or memory runs out.
 */
osal_sem_t osal_sem_create(uint32_t initial, uint32_t max);

/**
 * @brief Delete a semaphore.
 *
 * @param s The semaphore. NULL is ignored.
 */
void osal_sem_delete(osal_sem_t s);

/**
 * @brief Take one count from a semaphore.
 *
 * From an interrupt only #OSAL_NO_WAIT is allowed.
 *
 * @param s          The semaphore.
 * @param timeout_ms How long to wait for a count.
 * @retval OSAL_OK       One count was taken.
 * @retval OSAL_ETIMEOUT The count was still 0 when the timeout expired.
 * @retval OSAL_EINVAL   @p s is NULL, or the call was made from an interrupt with a timeout.
 */
int osal_sem_wait(osal_sem_t s, uint32_t timeout_ms);

/**
 * @brief Give one count to a semaphore.
 *
 * Callable from interrupts. A waiting thread of higher priority than the caller runs before
 * this call returns.
 *
 * @param s The semaphore.
 * @retval OSAL_OK     The count was raised, or a waiter was woken.
 * @retval OSAL_EFULL  The count was already at its maximum and is left unchanged.
 * @retval OSAL_EINVAL @p s is NULL.
 */
int osal_sem_post(osal_sem_t s);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_SEM_H */
