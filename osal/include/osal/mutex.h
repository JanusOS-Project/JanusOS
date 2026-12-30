/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: mutexes.
 */
#ifndef OSAL_MUTEX_H
#define OSAL_MUTEX_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create a mutex.
 *
 * Mutexes are not recursive.
 *
 * @return The mutex handle, or NULL if memory runs out.
 */
osal_mutex_t osal_mutex_create(void);

/**
 * @brief Delete a mutex.
 *
 * @param m The mutex. NULL is ignored.
 */
void osal_mutex_delete(osal_mutex_t m);

/**
 * @brief Lock a mutex.
 *
 * Not callable from interrupts.
 *
 * @param m          The mutex.
 * @param timeout_ms How long to wait for the mutex.
 * @retval OSAL_OK       The caller now holds the mutex.
 * @retval OSAL_ETIMEOUT Another thread still held the mutex when the timeout expired.
 * @retval OSAL_EINVAL   @p m is NULL, the caller already holds the mutex, or the call was made
 *                       from an interrupt.
 */
int osal_mutex_lock(osal_mutex_t m, uint32_t timeout_ms);

/**
 * @brief Unlock a mutex.
 *
 * Not callable from interrupts.
 *
 * @param m The mutex.
 * @retval OSAL_OK     The mutex was released.
 * @retval OSAL_EINVAL @p m is NULL, the caller does not hold the mutex, or the call was made from
 *                     an interrupt.
 */
int osal_mutex_unlock(osal_mutex_t m);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_MUTEX_H */
