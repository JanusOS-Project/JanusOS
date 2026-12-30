/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: interrupts.
 */
#ifndef OSAL_IRQ_H
#define OSAL_IRQ_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Disable interrupts.
 *
 * Calls may nest; each osal_irq_unlock() restores the state saved by the matching lock.
 *
 * @return The interrupt state before this call, for osal_irq_unlock().
 */
osal_irq_state_t osal_irq_lock(void);

/**
 * @brief Restore the interrupt state saved by osal_irq_lock().
 *
 * @param state The value returned by the matching osal_irq_lock().
 */
void osal_irq_unlock(osal_irq_state_t state);

/**
 * @brief Tell whether the caller runs in an interrupt.
 *
 * Timer callbacks run in thread context, so this is false in them.
 *
 * @return true in an interrupt handler, false in a thread.
 */
bool osal_in_isr(void);

/**
 * @brief Name the device an interrupt line belongs to, for a report.
 *
 * @param irq The line's number, counted from 0 as in devicetree.
 * @return The name of the enabled devicetree node with that line, such as "gpio@500a0000", of the
 *         first one if several share it; NULL if none has it. A constant.
 */
const char *osal_irq_device(unsigned int irq);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_IRQ_H */
