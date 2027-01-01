/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A watch's panel in the place of the tests' display: it has what is drawn again and nothing else,
 * in areas on multiples of its alignment. What it has has to be what it would have if all of the
 * screen were drawn now, after every frame.
 */
#ifndef TESTS_WM_PANEL_H
#define TESTS_WM_PANEL_H

#include <stdbool.h>
#include <stdint.h>

/* From here on, at the display's resolution, with all of the screen drawn once. False without the
 * memory */
bool panel_start(int32_t align);
/* After each turn of the gui: compare, if it has drawn and has nothing left to draw */
void panel_look(const char *file, unsigned int line);
/* A pixel it has, RGB565 */
uint16_t panel_at(int32_t x, int32_t y);
/* Say what there was to see, of which there have to be so many frames, and the pixels they took */
void panel_stop(const char *what, unsigned int frames);

#endif /* TESTS_WM_PANEL_H */
