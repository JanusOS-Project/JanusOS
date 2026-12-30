// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The launcher's grid filled from the catalog. Closing it keeps where the grid was and its zoom,
 * which the next opening starts at.
 */
#include "model.h"

#include "osal/mem.h"
#include <string.h>

void launcher_model_close(struct launcher_model *m)
{
	/* Persist only the resting viewport, never a launch magnification. */
	if (m->grid.nodes && !honey_resting(&m->grid)) {
		struct honey_motion settle;
		honey_restore(&m->grid, &settle, 0);
		honey_tick(&m->grid, &settle, 1401);
	}
	osal_free(m->nodes);
	osal_free(m->slots);
	m->slots = NULL;
	m->nodes = NULL;
	m->grid.nodes = NULL;
	m->grid.count = 0;
}

bool launcher_model_open(struct launcher_model *m, const struct apps_catalog *catalog, int width,
			 int height)
{
	/* Place 0 always belongs to the watch face, the others to the destinations in order. */
	unsigned count = 1, index = 1;
	struct honeycomb saved = m->grid;

	if (!catalog || m->slots)
		return false;
	for (size_t i = 0; i < catalog->count; i++)
		if (!(catalog->items[i]->flags & APP_HIDDEN))
			count++;
	if (count > 4096)
		return false;
	m->slots = osal_malloc(count * sizeof(*m->slots));
	m->nodes = osal_malloc(count * sizeof(*m->nodes));
	if (!m->slots || !m->nodes ||
	    !honey_init(&m->grid, width, height, saved.zoom ? saved.zoom : HONEY_NORMAL_ZOOM,
			m->nodes, count)) {
		launcher_model_close(m);
		return false;
	}
	memset(m->slots, 0, count * sizeof(*m->slots));
	for (size_t i = 0; i < catalog->count; i++) {
		if (!(catalog->items[i]->flags & APP_HIDDEN))
			m->slots[index++] = catalog->items[i];
	}
	if (saved.width == width && saved.height == height) {
		m->grid.x = saved.x;
		m->grid.y = saved.y;
		honey_bound(&m->grid, 0);
	}
	return true;
}

const struct apps_desc *launcher_slot(const struct launcher_model *m, unsigned index)
{
	return index < m->grid.count ? m->slots[index] : NULL;
}

const struct apps_desc *launcher_target(const struct launcher_model *m, unsigned index)
{
	const struct apps_desc *app = launcher_slot(m, index);

	return app && !(app->flags & APP_UNAVAILABLE) ? app : NULL;
}

struct gui_transform launcher_geometry(const struct honeycomb *g, struct honey_cell cell, int p)
{
	/* Grow the aperture to the screen diagonal. The image underneath
     * keeps its aspect ratio. When the circle reaches the narrow edge
     * the picture is already at native size and only the clip grows. */
	int radius = honey_radius(g, cell.r, p);
	int span = LV_MIN(g->width, g->height);
	int diameter = LV_MIN(2 * radius, span);
	int w = g->width * diameter / span;
	int h = g->height * diameter / span;
	int left = (cell.x - g->width / 2) * (span - diameter) / LV_MAX(1, span - 2 * cell.r) +
		   g->width / 2 - w / 2;
	int top = (cell.y - g->height / 2) * (span - diameter) / LV_MAX(1, span - 2 * cell.r) +
		  g->height / 2 - h / 2;
	return (struct gui_transform){ .bounds = { left, top, left + w - 1, top + h - 1 },
				       .radius = radius,
				       .circular = true,
				       .opacity = LV_MIN(255, p * 255 / 205) };
}
