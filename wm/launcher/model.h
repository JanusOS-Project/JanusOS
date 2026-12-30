/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The launcher's model: which destination is at which place of the grid, and the shape of a page
 * that grows out of an icon.
 */
#ifndef LAUNCHER_MODEL_H
#define LAUNCHER_MODEL_H

#include "apps/apps.h"
#include "gui/honeycomb.h"
#include "gui/compositor.h"

struct launcher_model {
	struct honeycomb grid;
	struct honey_node *nodes;
	const struct apps_desc **slots;
};

bool launcher_model_open(struct launcher_model *m, const struct apps_catalog *catalog, int width,
			 int height);
void launcher_model_close(struct launcher_model *m);
/* The destination at a place, NULL for the watch face's and past the last one */
const struct apps_desc *launcher_slot(const struct launcher_model *m, unsigned index);
/* The same as far as it opens: NULL for an unavailable one too */
const struct apps_desc *launcher_target(const struct launcher_model *m, unsigned index);
struct gui_transform launcher_geometry(const struct honeycomb *g, struct honey_cell cell, int p);
#endif
