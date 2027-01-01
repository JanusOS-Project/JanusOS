/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A finger that moves by the board's clock, for scripts that measure how a page follows it
 * (finger.c). Private to the mps2 port.
 */
#ifndef PORTS_MPS2_FINGER_H
#define PORTS_MPS2_FINGER_H

#include "lvgl.h"

#include <stdbool.h>

/*
 * "finger drag X0 Y0 X1 Y1 SPEED", in px and px/s, "finger tap X Y MS", "finger swipe X0 Y0 X1 Y1
 * SPEED EVERY LOSE BEND REST", which makes a point every EVERY ms and loses one in LOSE, 0 for
 * none, goes BEND px to the side on the way and stays at its end for REST ms, or "finger none MS"
 * to look at the frames alone, with what follows "finger" in args. False if it is none of them, or
 * one is still under way
 */
bool finger_cmd(const char *args);
/* A frame has gone to the bridge */
void finger_frame(lv_display_t *disp);
/* A turn of the GUI loop: says what was seen of a finger that is done */
void finger_poll(void);

/* The finger at (x, y), or let go, from any context (screen.c) */
void screen_finger(int32_t x, int32_t y, bool pressed);

#endif /* PORTS_MPS2_FINGER_H */
