/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * LVGL's built-in font in every size, for the one letter or symbol in the middle of an icon.
 */
#ifndef LAUNCHER_LETTERS_H
#define LAUNCHER_LETTERS_H

#include "lvgl.h"

/* The font in a size in pixels, for good. It is built in at a few sizes: from the next larger one
 * a glyph is shrunk about the middle of its line, in which it must stand alone. A size above the
 * largest gives that one. The GUI thread only. */
const lv_font_t *launcher_letters(int size);

#endif
