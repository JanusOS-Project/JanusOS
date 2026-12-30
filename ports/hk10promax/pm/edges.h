/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Keep short key presses latched until the UI sees them.
 */

#ifndef JANUS_HK10_PM_EDGES_H
#define JANUS_HK10_PM_EDGES_H

#include <stdbool.h>
#include <stdint.h>

struct sf32lb_wake;

bool wake_keys_armed(void);
bool wake_keys_pending(void);
void wake_edges_replay(const struct sf32lb_wake *wake);

/* The devicetree name of the device whose wake pin is the only one in the mask, or NULL */
const char *wake_pin_device(uint32_t pins);

#endif
