/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The default port listens to both buttons for the lifetime of the UI.
 */

#ifndef JANUS_PORT_WAKE_BUTTONS_H
#define JANUS_PORT_WAKE_BUTTONS_H

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <zephyr/device.h>
#include <zephyr/pm/device_runtime.h>

#define PORT_BUTTONS DEVICE_DT_GET(DT_PARENT(DT_ALIAS(crown_key)))

BUILD_ASSERT(DT_SAME_NODE(DT_PARENT(DT_ALIAS(crown_key)), DT_PARENT(DT_ALIAS(down_key))));

/* Call once before the UI starts. Even when the pads keep their input
 * configuration, a suspended gpio-keys device disables both interrupts.
 * Keep this reference when the display and rotation contacts are parked. */
static inline int port_buttons_start(void)
{
	if (!device_is_ready(PORT_BUTTONS))
		return -ENODEV;
	return pm_device_runtime_get(PORT_BUTTONS);
}

/* Subscribe once after acquiring gpio-keys. Requires local GPIOs that
 * support interrupt-context reads. Returns zero or a negative errno. */
int port_buttons_listen(void);

/* True while the original wake press remains physically asserted. */
bool port_button_waking(uint8_t mask);

#endif
