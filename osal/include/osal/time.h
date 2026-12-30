/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: sleeping and the time.
 */
#ifndef OSAL_TIME_H
#define OSAL_TIME_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Block the calling thread for a while.
 *
 * @param ms Milliseconds to sleep. 0 only yields to ready threads of the same priority and
 *           does not let time advance.
 */
void osal_sleep_ms(uint32_t ms);

/**
 * @brief Get the time since the kernel started.
 *
 * @return Milliseconds since the kernel started, wrapping after about 49 days.
 */
uint32_t osal_time_ms(void);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_TIME_H */
