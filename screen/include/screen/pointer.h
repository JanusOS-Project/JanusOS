/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief A touch panel's points, kept in order for LVGL.
 *
 * LVGL reads a pointer input device every few ms and takes one point from it each time. One that
 * only keeps where the finger is now loses what came between two reads: the point the finger went
 * down at, if it moved on before the read, and a tap that went down and up in between. The
 * points reported here wait in a queue instead, and LVGL reads all of them at each read, one
 * after the other, each with the time it was reported at. They are kept on the screen: a point
 * past an edge is at that edge.
 */
#ifndef GUI_POINTER_H
#define GUI_POINTER_H

#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A pointer input device whose points wait in a queue. */
struct gui_pointer;

/**
 * @brief Set who is told that a point came into an empty queue, so that LVGL reads it at once.
 *
 * One for all pointers; a later call replaces it. Without one, a point waits for LVGL's next
 * read of the device.
 *
 * @param notify Called with the pointer's input device on the thread that reports the point, not
 *               the gui thread: it may only pass the device on to the gui thread, and call
 *               nothing of LVGL. NULL for none.
 */
void gui_pointer_wake(void (*notify)(lv_indev_t *));

/**
 * @brief Make a pointer input device that reads its points from a queue.
 *
 * On the gui thread, after the display is made.
 *
 * @param disp The display it points on, whose size bounds its points.
 * @return It, or NULL if @p disp is NULL or out of memory.
 */
struct gui_pointer *gui_pointer_create(lv_display_t *disp);

/**
 * @brief Tell LVGL's input device.
 *
 * @param p The pointer.
 * @return Its input device.
 */
lv_indev_t *gui_pointer_indev(struct gui_pointer *p);

/**
 * @brief Report a point: where the finger is, and whether it touches.
 *
 * From any thread, but not an interrupt. When CONFIG_JANUS_SCREEN_POINTER_QUEUE_LEN points wait
 * already, the oldest that only moves the finger goes; a finger going down or up is kept.
 *
 * @param p       The pointer; ignored if NULL.
 * @param x       Where, across.
 * @param y       Where, down.
 * @param pressed Whether the finger touches.
 */
void gui_pointer_report(struct gui_pointer *p, int32_t x, int32_t y, bool pressed);

#ifdef __cplusplus
}
#endif

#endif /* GUI_POINTER_H */
