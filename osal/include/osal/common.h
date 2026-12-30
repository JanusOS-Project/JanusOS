/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: what every call shares, the error codes, priorities and handle types.
 */
#ifndef OSAL_COMMON_H
#define OSAL_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Timeout: fail at once instead of blocking. */
#define OSAL_NO_WAIT 0u
/** Timeout: block until the operation completes. */
#define OSAL_WAIT_FOREVER UINT32_MAX

/** Success. */
#define OSAL_OK 0
/** Unspecified failure. */
#define OSAL_ERROR (-1)
/** The operation did not complete within the timeout, #OSAL_NO_WAIT included. */
#define OSAL_ETIMEOUT (-2)
/** Out of memory. */
#define OSAL_ENOMEM (-3)
/** Invalid argument, or a call not allowed in the current context. */
#define OSAL_EINVAL (-4)
/** A semaphore is already at its maximum count. */
#define OSAL_EFULL (-5)

/** Thread priority: #OSAL_PRIO_HIGHEST (0) is the highest, #OSAL_PRIO_LOWEST the lowest. */
typedef uint8_t osal_prio_t;
/** Number of thread priorities. */
#define OSAL_PRIO_COUNT 32
/** Highest thread priority. */
#define OSAL_PRIO_HIGHEST 0
/** Lowest thread priority. */
#define OSAL_PRIO_LOWEST (OSAL_PRIO_COUNT - 1)

/** Thread handle. */
typedef struct osal_thread *osal_thread_t;
/** Mutex handle. */
typedef struct osal_mutex *osal_mutex_t;
/** Counting semaphore handle. */
typedef struct osal_sem *osal_sem_t;
/** Message queue handle. */
typedef struct osal_queue *osal_queue_t;
/** Software timer handle. */
typedef struct osal_timer *osal_timer_t;
/** Event flags handle. */
typedef struct osal_event *osal_event_t;
/** Work queue handle. */
typedef struct osal_workq *osal_workq_t;
/** Work item handle. */
typedef struct osal_work *osal_work_t;
/** Interrupt state saved by osal_irq_lock(). */
typedef uintptr_t osal_irq_state_t;

#ifdef __cplusplus
}
#endif

#endif /* OSAL_COMMON_H */
