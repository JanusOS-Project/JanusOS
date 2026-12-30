/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What wm_input() (input.c) and the layer stack (layer.c) are to each other. On the gui thread.
 */
#ifndef WM_LAYER_INPUT_H
#define WM_LAYER_INPUT_H

#include "wm/input.h"

/* Give an event to the layer on top alone; returns whether that took it. For wm_input(), from which
 * every event a layer is to have comes through here, once: tests watch this call */
bool layer_input(const struct wm_input *ev);

/* The screen went dark: what waits is dropped */
void input_dark(void);

#endif /* WM_LAYER_INPUT_H */
