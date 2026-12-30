/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief JBM's screen, see ui.c.
 */
#ifndef JBM_UI_H
#define JBM_UI_H

#include "lvgl.h"

/**
 * @brief Build the screen on disp, which follows the install from then on; on the gui thread.
 *
 * @param disp The display.
 */
void ui_start(lv_display_t *disp);

/**
 * @brief Somebody touched a key, the crown or the panel: the screen is lit again if it was dark
 * (rest.h). From any thread.
 */
void ui_touched(void);

/**
 * @brief Start the gui thread, which builds the screen through the port (gui.c).
 *
 * @return 0, or -ENOMEM.
 */
int ui_thread_start(void);

#endif /* JBM_UI_H */
