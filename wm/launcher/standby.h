/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The launcher's standby picture: the closed menu's grid, drawn ahead while the root is idle, so
 * that the menu opens with it at once. One at most, given up when memory is short or it is out of
 * date.
 */
#ifndef LAUNCHER_STANDBY_H
#define LAUNCHER_STANDBY_H

#include "model.h"

void standby_prepare(void);
void standby_warm(void);
void standby_cancel(void);
void standby_clear(void);
void standby_save(const struct honeycomb *g, unsigned artwork, gui_surface_t id);
gui_surface_t standby_take(const struct honeycomb *g);
#endif
