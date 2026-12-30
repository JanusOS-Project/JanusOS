/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief What the firmware leaves to the board it runs on.
 *
 * main/ is the same on every board. It calls the port_*() functions below, and
 * ports/port_default.c gives each a __weak default, which suits a board whose screen and touch
 * panel have Zephyr drivers. A port, ports/<board>/, overrides only the functions that differ;
 * -Wmissing-prototypes catches one whose name is misspelled and so overrides nothing.
 */
#ifndef JANUS_PORT_H
#define JANUS_PORT_H

#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

struct device;

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Set up what the board needs before the scheduler starts.
 *
 * Called from main() once osal and the data center are up. Nothing may block here.
 * The default does nothing.
 *
 * @return 0, or nonzero to stop with port_exit().
 */
int port_init(void);

/**
 * @brief Run the UI.
 *
 * Called in the gui thread after lv_init(). It creates the display and the input devices,
 * calls main_ui_start() and then runs LVGL, normally through main_gui_loop(). The default is
 * port_default_gui().
 *
 * @return Only to end the firmware, with the status to end it with.
 */
int port_gui(void);

/**
 * @brief End the firmware.
 *
 * Called when port_init() fails or port_gui() returns. The default is port_default_exit().
 *
 * @param status 0 for a normal end.
 */
void port_exit(int status);

/**
 * @brief The default UI: the display chosen as zephyr,display, and the touch panel chosen as
 * zephyr,touch for its pointer.
 *
 * Here for ports that override port_gui() and still use the default in some of their modes.
 *
 * @return Nonzero if the display is missing or not ready; otherwise it does not return.
 */
int port_default_gui(void);

/**
 * @brief The keys, the crown and the screen that goes dark, for a port_gui() with a loop of its
 * own; port_default_gui() has them already.
 *
 * Once, in the gui thread, after main_ui_start(). Only in a build with a screen timeout,
 * CONFIG_JANUS_SCREEN_IDLE_MS.
 *
 * @param disp The display the UI shows on, which screen_blank() turns dark.
 */
void port_input_start(lv_display_t *disp);

/**
 * @brief Hand what came from the keys and the crown to window management, and turn the screen dark
 * or lit; at each turn of the loop after port_input_start().
 */
void port_input_poll(void);

/**
 * @brief Whether the screen stays lit, however long nobody uses the watch, for a simulator's
 * pictures; it does not until told so. In the gui thread.
 *
 * @param on True to stay lit. With false the time until it goes dark starts anew.
 */
void port_input_stay_lit(bool on);

/**
 * @brief The display of the default UI, brought up if it was deferred.
 *
 * The default is port_default_display(); a port overrides it for a display of its own, or a
 * simulator's that does not come up.
 *
 * @return The display, or NULL if none comes up or the devicetree has none.
 */
const struct device *port_display(void);

/**
 * @brief The default display: the zephyr,display chosen node's, or, if it does not come up, the
 * first other display that does.
 *
 * Looked for once: the same each time after, NULL again if none came up.
 *
 * @return The display, or NULL if none comes up or the devicetree has none.
 */
const struct device *port_default_display(void);

/**
 * @brief The default end: say so on the console and stop the calling thread.
 *
 * @param status As for port_exit().
 */
void port_default_exit(int status);

/**
 * @brief Build the UI on a display; for port_gui(), once the display exists.
 *
 * @param disp The display the UI shows on.
 */
void main_ui_start(lv_display_t *disp);

/**
 * @brief Run LVGL for ever; for port_gui().
 *
 * @param poll Called before each run of LVGL's timers, e.g. to take in input; may be NULL.
 * @param max_sleep_ms The longest the loop sleeps, so that poll() keeps up with the input.
 */
void main_gui_loop(void (*poll)(void), uint32_t max_sleep_ms);

/**
 * @brief One turn of the main loop, without the sleep; for port_gui().
 *
 * For a port that keeps its own time, such as a script that drives the gui.
 *
 * @return How many ms until LVGL is due again.
 */
uint32_t main_gui_step(void);

#ifdef __cplusplus
}
#endif

#endif /* JANUS_PORT_H */
