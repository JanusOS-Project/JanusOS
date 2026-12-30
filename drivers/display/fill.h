/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * How much of a dark panel's memory is known, so that it is lit with the frame that was drawn.
 */

#ifndef JANUS_PANEL_FILL_H
#define JANUS_PANEL_FILL_H

#include <zephyr/sys/util.h>

#include <stdbool.h>
#include <stdint.h>

/* The rows from the top that were written since the panel went dark; 0 as it does */
struct panel_fill {
	uint16_t rows;
};

/*
 * An area written, its size on the panel checked. Rows count from the top down and only whole:
 * a frame comes so in one write or in strips, as LVGL sends it out of a small draw buffer. After
 * a strip that is missing none counts until it comes.
 */
static inline void panel_fill_add(struct panel_fill *fill, uint16_t panel_width, uint16_t y,
				  uint16_t width, uint16_t height)
{
	if (width == panel_width && y <= fill->rows)
		fill->rows = MAX(fill->rows, y + height);
}

/* Whether nothing of the panel's memory is left as it was */
static inline bool panel_fill_whole(const struct panel_fill *fill, uint16_t panel_height)
{
	return fill->rows >= panel_height;
}

#endif
