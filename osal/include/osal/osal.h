/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OS abstraction layer: every osal header at once.
 *
 * Code above osal uses threads, locks, queues, event flags, timers, work queues and the kernel
 * heap only through the osal headers, one per subsystem; this one includes them all. Every
 * backend implements exactly the semantics documented here; where an RTOS behaves differently,
 * the backend hides the difference.
 *
 * Conventions shared by every call:
 * - Timeouts are in milliseconds: #OSAL_NO_WAIT returns at once, #OSAL_WAIT_FOREVER blocks
 *   until the operation completes.
 * - Calls returning @c int return #OSAL_OK on success and a negative OSAL_E* code on failure.
 * - Create calls return NULL on failure.
 * - Objects are allocated from the kernel heap; create them at startup where possible.
 */
#ifndef OSAL_OSAL_H
#define OSAL_OSAL_H

#include "osal/common.h"
#include "osal/kernel.h"
#include "osal/thread.h"
#include "osal/time.h"
#include "osal/mutex.h"
#include "osal/sem.h"
#include "osal/queue.h"
#include "osal/event.h"
#include "osal/timer.h"
#include "osal/workq.h"
#include "osal/irq.h"
#include "osal/mem.h"
#include "osal/wdog.h"

#endif /* OSAL_OSAL_H */
