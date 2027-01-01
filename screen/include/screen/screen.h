/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The screen and the touch panel under LVGL, as the devicetree describes them.
 *
 * A board whose screen and touch panel have Zephyr drivers only describes them in its
 * devicetree: the screen as the zephyr,display chosen node, which must take RGB565, and the
 * panel as zephyr,touch. The screen may be zephyr,deferred-init, for JBM that shares the board's
 * devicetree: it is brought up here, as the UI starts; and its node's pixel-align, if it has
 * one, is what every area LVGL redraws is rounded out to. A board whose panel may have one of a
 * few driver ICs describes each as a display, the one it chooses first: when the chosen one does
 * not come up, the other displays are brought up in turn, the first that comes up the screen, of
 * the chosen one's size and pixel-align. When none comes up, the UI is drawn into memory and
 * shown nowhere, at the size the devicetree gives the chosen display: the touch panel, the
 * buttons and Bluetooth still reach it, and the gui thread, going on, still feeds the watchdog.
 */
#ifndef JANUS_SCREEN_SCREEN_H
#define JANUS_SCREEN_SCREEN_H

#include "lvgl.h"

struct device;

/**
 * @brief The display of the devicetree, brought up if it was deferred.
 *
 * Looked for once: the same each time after, NULL again if none came up.
 *
 * @return The display, or NULL if none comes up or the devicetree has none.
 */
const struct device *screen_display(void);

/**
 * @brief Make LVGL's display on a screen, of the screen's size, and the touch panel's input.
 *
 * The buffers are osal's, the one heap; every area LVGL redraws goes to the display through its
 * driver, or nowhere without one.
 *
 * @param dev The screen's display, screen_display() or a port's own; NULL for none, drawn at
 * the size the devicetree gives the chosen display.
 *
 * @return LVGL's display, or NULL if the display does not take RGB565, there is none and the
 * devicetree gives no size to draw at, or there is no memory for the buffers.
 */
lv_display_t *screen_start(const struct device *dev);

/**
 * @brief The devicetree's touch panel as the input of a display screen_start() did not make.
 *
 * For a port that draws its screen itself, on the gui thread. Without a touch panel, nothing.
 *
 * @param disp The port's display.
 */
void screen_touch(lv_display_t *disp);

/**
 * @brief Grow an area LVGL is to redraw to what the panel takes.
 *
 * For a display's LV_EVENT_INVALIDATE_AREA, whose parameter is the area. A port that draws its
 * screen itself rounds with this as screen_start() does. The screen's sides are multiples of
 * @p align, so the area stays on it.
 *
 * @param area  The area, on the screen.
 * @param align The panel's pixel-align, in pixels.
 */
static inline void screen_align(lv_area_t *area, int32_t align)
{
	area->x1 -= area->x1 % align;
	area->y1 -= area->y1 % align;
	area->x2 += align - 1 - area->x2 % align;
	area->y2 += align - 1 - area->y2 % align;
}

/**
 * @brief Attach a brightness change to the next visible frame on the GUI thread.
 * @param disp LVGL display.
 * @param percent Brightness from 0 to 100. Zero selects the lowest visible level.
 */
void screen_brightness(lv_display_t *disp, uint8_t percent);

/**
 * @brief Blank the screen, or light it again with a new frame.
 *
 * On the gui thread. Blanking first waits for a transfer still on its way to the panel.
 * Unblanking only asks LVGL to draw the whole screen: the panel is lit once that frame is
 * written, so the old one is never seen.
 *
 * @param disp  The display screen_start() returned, or the port's own (screen_port_blank()).
 * @param blank True to blank, false to light.
 * @retval 0       Done, or the screen was so already, or @p disp is shown nowhere.
 * @retval -ENODEV The devicetree has no display, and the port has none either.
 * @return Otherwise the display driver's negative errno: the screen counts as still lit.
 */
int screen_blank(lv_display_t *disp, bool blank);

/**
 * @brief How a display is blanked that a port draws itself, with none in the devicetree.
 *
 * For such a port, before its UI starts. Not in a build with a display in the devicetree.
 *
 * @param blank What screen_blank() calls, to do and return what it says above.
 */
void screen_port_blank(int (*blank)(lv_display_t *disp, bool blank));

#ifdef CONFIG_JANUS_SCREEN_DEVICE_PM
/**
 * @brief Suspend managed devices after a successful idle blank. GUI thread only.
 * @param wake Signal the GUI when a later resume request completes.
 */
void screen_suspend(void (*wake)(void));

/**
 * @brief Start or collect a resume before unblanking. GUI thread only.
 * @return Zero when powered, -EINPROGRESS while waiting or another negative
 * errno on failure. The next press can retry a failed resume.
 */
int screen_resume(void);
#endif

#endif /* JANUS_SCREEN_SCREEN_H */
