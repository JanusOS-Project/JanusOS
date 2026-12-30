/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Battery and power overlays share one modal slot on the GUI thread.
 */

#ifndef JANUS_BATTERY_OVERLAY_H
#define JANUS_BATTERY_OVERLAY_H

#include <stdbool.h>

void battery_start(void);
void battery_poll(void);
void battery_open(void);
void battery_close(void);
bool battery_active(void);
bool power_preparing(void);

#endif
