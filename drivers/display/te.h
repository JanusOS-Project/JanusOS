/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Wait for a single tearing-effect pulse using the Zephyr GPIO driver.
 */

#ifndef JANUS_PANEL_TE_H
#define JANUS_PANEL_TE_H

#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>

/* Keep the line masked between frames, including static lit displays.
 * The panel lock serializes this wait with blanking and device PM. */
static inline int panel_next_te(const struct gpio_dt_spec *pin, struct k_sem *edge,
				k_timeout_t timeout)
{
	int rc, mask;

	k_sem_reset(edge);
	rc = gpio_pin_interrupt_configure_dt(pin, GPIO_INT_EDGE_TO_ACTIVE);
	if (!rc)
		rc = k_sem_take(edge, timeout);
	mask = gpio_pin_interrupt_configure_dt(pin, GPIO_INT_DISABLE);
	return mask ? mask : rc;
}

#endif
