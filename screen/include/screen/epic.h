/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Optional LVGL composition on the GUI thread.
 */
#ifndef JANUS_SCREEN_EPIC_H
#define JANUS_SCREEN_EPIC_H

#include "lvgl.h"

#include <stddef.h>
#include <stdint.h>

/** Work offered to the hardware draw unit. */
enum epic_policy {
	EPIC_SOFTWARE, /**< Use the LVGL software renderer. */
	EPIC_AUTO, /**< Apply cost and image fidelity limits. */
	EPIC_FORCE, /**< Attempt every representable operation for diagnostics. */
};

/** @brief Register the selected blitter once after LVGL initialization. */
void epic_draw_init(void);

/**
 * @brief Drain outstanding tasks before changing dispatch policy.
 * @param mode Policy for subsequent tasks.
 */
void epic_draw_policy(enum epic_policy mode);

/**
 * @brief Take the memory in which the draw unit stages its bands, to compose others there.
 *
 * Outstanding tasks are drained first. The memory is the caller's until the last copy has been
 * waited for, as long as the GUI thread has LVGL draw nothing else.
 * @param to Where epic_band_copy() is to copy to.
 * @param size Receives the size of the memory in bytes.
 * @return The memory, aligned to a cache line. NULL without a blitter, with EPIC_SOFTWARE, or if
 *         the buffer shares a cache line with other data.
 */
void *epic_bands_open(const lv_draw_buf_t *to, size_t *size);

/**
 * @brief Start to copy RGB565 pixels from that memory into the buffer it was taken for.
 * @param to First pixel to write. Nobody touches the buffer until the copy has been waited for.
 * @param to_stride Pixels from one row of it to the next.
 * @param from First pixel to read.
 * @param from_stride Pixels from one row of it to the next.
 * @param width Pixels a row.
 * @param height Rows.
 * @return Zero, or a negative errno if nothing was started.
 */
int epic_band_copy(uint16_t *to, unsigned to_stride, const uint16_t *from, unsigned from_stride,
		   unsigned width, unsigned height);

/**
 * @brief Start to copy as epic_band_copy() does, and darken the pixels on the way.
 *
 * The engine mixes them with black, and reads and writes no more than for a copy.
 * A channel may differ in its last bit from what the CPU makes of it.
 * @param to First pixel to write.
 * @param to_stride Pixels from one row of it to the next.
 * @param from First pixel to read.
 * @param from_stride Pixels from one row of it to the next.
 * @param width Pixels a row.
 * @param height Rows.
 * @param light How much is left of each pixel's light, in 32nds, 31 at most.
 * @return Zero, or a negative errno if nothing was started.
 */
int epic_band_dim(uint16_t *to, unsigned to_stride, const uint16_t *from, unsigned from_stride,
		  unsigned width, unsigned height, unsigned light);

/**
 * @brief Wait for the copy started last.
 * @return Zero, or a negative errno if any of it may be missing.
 */
int epic_band_wait(void);

#ifdef CONFIG_JANUS_EPIC_DRAW_TEST
/** @brief Inject a failure after one committed band of the next accelerated draw. */
void epic_draw_fail_second(void);
#endif

#endif /* JANUS_SCREEN_EPIC_H */
