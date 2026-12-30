// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: interrupts.
 */
#include "internal.h"

#include <zephyr/devicetree.h>

#if DT_NODE_EXISTS(DT_NODELABEL(nvic))
/* Every line of an enabled node; those of another controller, such as a GPIO port, do not count */
#define LINE(i, node)                                                                             \
	{ DT_IRQN_BY_IDX(node, i), DT_SAME_NODE(DT_IRQ_INTC_BY_IDX(node, i), DT_NODELABEL(nvic)), \
	  DT_NODE_FULL_NAME(node) },
#define LINES(node) LISTIFY(DT_NUM_IRQS(node), LINE, (), node)

static const struct {
	uint16_t irq;
	bool core;
	const char *device;
} s_lines[] = { DT_FOREACH_STATUS_OKAY_NODE(LINES) };
#endif

osal_irq_state_t osal_irq_lock(void)
{
	return (osal_irq_state_t)irq_lock();
}

void osal_irq_unlock(osal_irq_state_t state)
{
	irq_unlock((unsigned int)state);
}

bool osal_in_isr(void)
{
	return k_is_in_isr();
}

const char *osal_irq_device(unsigned int irq)
{
#if DT_NODE_EXISTS(DT_NODELABEL(nvic))
	for (size_t i = 0; i < ARRAY_SIZE(s_lines); i++) {
		if (s_lines[i].core && s_lines[i].irq == irq)
			return s_lines[i].device;
	}
#else
	ARG_UNUSED(irq);
#endif
	return NULL;
}
