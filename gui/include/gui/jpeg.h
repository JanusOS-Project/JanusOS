/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief A JPEG from outside made into pixels, in memory that its sender cannot make us exceed.
 *
 * Any thread but the GUI's own: a picture of 200 by 200 takes tens of ms on the watch. No object
 * of LVGL's is touched.
 */
#ifndef GUI_JPEG_H
#define GUI_JPEG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Bytes of a pixel: blue, green and red, in this order. */
#define GUI_JPEG_PIXEL 3

/** Where a picture goes, and how large it was. */
struct gui_jpeg {
	/** Room for @p max_w times @p max_h pixels of #GUI_JPEG_PIXEL bytes. */
	uint8_t *pixels;
	/** The largest picture that is taken. */
	uint16_t max_w, max_h;
	/** Set to its size. Its rows follow each other without a gap. */
	uint16_t w, h;
};

/**
 * @brief Decode a picture.
 *
 * Baseline JPEG in gray or colour, at 4:4:4, 4:2:2 or 4:2:0, as every camera and program writes it.
 *
 * @param out  Where it goes. @c w and @c h are set.
 * @param data The file, which may hold anything.
 * @param size Its bytes.
 * @return 0, or -1 for a picture of another kind, a larger one, one that is broken or ends too
 *         early, and without memory: 4 KB are used meanwhile. Then @c pixels holds anything.
 */
int gui_jpeg_decode(struct gui_jpeg *out, const uint8_t *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* GUI_JPEG_H */
