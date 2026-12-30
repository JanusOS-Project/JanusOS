/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * RGB565 pictures scaled by hand. Private to the gui.
 */
#ifndef GUI_CORE_RGB565_H
#define GUI_CORE_RGB565_H

#include <stdint.h>

/*
 * The picture at src, sw by sh pixels, sstride bytes a row, scaled into the one at dst, w by h,
 * dstride bytes a row: each pixel of dst the average of the pixels of src it covers, so that
 * lines thinner than a step fade rather than break up or go. Where dst is the larger, along
 * either side, each of its pixels is the one of src it falls on.
 *
 * dst may be src itself, with the same stride, as long as w is no more than sw and h no more
 * than sh: a row of dst is written only once the rows of src at it and below it that it covers
 * are read, and a pixel once the pixels at it and after it, and no later one needs those.
 */
void gui_rgb565_shrink(const uint8_t *src, uint32_t sstride, int32_t sw, int32_t sh, uint8_t *dst,
		       uint32_t dstride, int32_t w, int32_t h);

#endif /* GUI_CORE_RGB565_H */
