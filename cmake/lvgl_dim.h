/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * RGB565 black overlay for the LVGL software blend hook.
 */
#ifndef JANUS_LVGL_DIM_H
#define JANUS_LVGL_DIM_H

#include <stdint.h>
#include <string.h>

/* Same 5-bit weight as lv_color_16_16_mix(0, pixel, opa). One multiply
 * scales R and B in the low half and G in the high half. Swapping the
 * halves then covers the other three channels without cross-pixel carry. */
static inline uint32_t dim_channels(uint32_t pixels, uint32_t weight)
{
	const uint32_t mask = 0x07e0f81f;

	return (((pixels & mask) * weight) >> 5) & mask;
}

static inline uint32_t swap_pixels(uint32_t value)
{
	return (value >> 16) | (value << 16);
}

/* Called by LVGL only for an unmasked, constant fill with partial opacity.
 * A clipped row need not start at a word boundary or end on a pair. */
static inline uint16_t dim_single(uint16_t pixel, uint32_t weight)
{
	uint32_t both = dim_channels((uint32_t)pixel * 0x10001u, weight);

	return (uint16_t)(both | (both >> 16));
}

static inline void dim_rgb565(void *data, int32_t width, int32_t height, int32_t stride,
			      uint8_t opa)
{
	uint32_t weight = 32u - ((opa + 4u) >> 3);

	for (int32_t row = 0; row < height; row++) {
		uint16_t *dst = (uint16_t *)((uint8_t *)data + row * stride);
		int32_t n = width;

		if (n && ((uintptr_t)dst & 2)) {
			*dst = dim_single(*dst, weight);
			dst++;
			n--;
		}
		while (n >= 2) {
			uint32_t pair;

			memcpy(&pair, dst, sizeof(pair));
			if (pair) {
				pair = dim_channels(pair, weight) |
				       swap_pixels(dim_channels(swap_pixels(pair), weight));
				memcpy(dst, &pair, sizeof(pair));
			}
			dst += 2;
			n -= 2;
		}
		if (n)
			*dst = dim_single(*dst, weight);
	}
}

/* The configuration header is read before LVGL declares its types.
 * Access the descriptor only at the public extension point. */
#define LV_DRAW_SW_COLOR_BLEND_TO_RGB565_WITH_OPA(d)                                               \
	(lv_color_to_u16((d)->color) != 0 ?                                                        \
		 LV_RESULT_INVALID :                                                               \
		 (dim_rgb565((d)->dest_buf, (d)->dest_w, (d)->dest_h, (d)->dest_stride, (d)->opa), \
		  LV_RESULT_OK))
#endif
