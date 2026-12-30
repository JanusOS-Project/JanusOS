/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Screenshots of a simulated screen, on the host. Built against the host's C library and
 * libpng for the mps2 screen bridge.
 */
#ifndef PORTS_HOST_SHOT_H
#define PORTS_HOST_SHOT_H

#include <stdint.h>

/* The pixels that are not black in a w by h RGB565 frame buffer, inside its rounded corners */
unsigned long shot_lit(const uint16_t *fb, int w, int h, int corner);

/*
 * Save a w by h RGB565 frame buffer as an 8-bit RGB PNG at path, tinting dark red what lies
 * outside the screen's rounded corners of radius corner (0 for none), and print
 * "shot: PATH, N lit pixels". Returns 0, or -1 having said why.
 */
int shot_png(const char *path, const uint16_t *fb, int w, int h, int corner);

#endif /* PORTS_HOST_SHOT_H */
