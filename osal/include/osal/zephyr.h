/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief How osal maps onto Zephyr, for code that also uses Zephyr directly.
 *
 * Only for the places that may include Zephyr themselves (runtime, drivers, main, ports), so
 * that what they make lines up with osal's. Nothing here uses a Zephyr type.
 */
#ifndef OSAL_ZEPHYR_H
#define OSAL_ZEPHYR_H

#include "osal/osal.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Get the Zephyr priority osal threads of a priority run at.
 *
 * @param prio An osal priority.
 * @return The Zephyr priority, a preemptible one, or #OSAL_EINVAL if @p prio is not below
 *         #OSAL_PRIO_COUNT, which osal_thread_create() refuses as well.
 */
int osal_zephyr_prio(osal_prio_t prio);

/**
 * @brief Who decides whether a fault ends only the thread that made it: the runtime, for its
 * app threads (runtime/isolation/fault.c).
 *
 * @param contain Called first with the fault's reason, a K_ERR_*, and its struct arch_esf, or
 *                NULL; true ends the thread alone, false stops the system. NULL for none: every
 *                fault stops it.
 */
void osal_zephyr_on_fault(bool (*contain)(unsigned int reason, const void *esf));

/**
 * @brief Who records a fault that stops the system, before it stops: the crash slot of the log
 * RAM (logram/crash.c).
 *
 * @param record Called with the fault's reason and its struct arch_esf, or NULL; NULL for none.
 */
void osal_zephyr_on_fatal(void (*record)(unsigned int reason, const void *esf));

#ifdef __cplusplus
}
#endif

#endif /* OSAL_ZEPHYR_H */
