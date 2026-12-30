/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: starting the kernel.
 */
#ifndef OSAL_KERNEL_H
#define OSAL_KERNEL_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the kernel.
 *
 * Must be called once, before any other osal call. Objects and threads may be created after it
 * returns; they start running once osal_kernel_start() is called.
 */
void osal_kernel_init(void);

/**
 * @brief Start the scheduler.
 *
 * Never returns.
 */
void osal_kernel_start(void);

/**
 * @brief Get the kernel name and version.
 *
 * @return A static string such as "Zephyr 4.5.0".
 */
const char *osal_kernel_name(void);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_KERNEL_H */
