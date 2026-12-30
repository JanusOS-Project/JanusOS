/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Cancellable GUI-side construction of a staged component.
 */
#ifndef GUI_LOADER_VIEW_H
#define GUI_LOADER_VIEW_H
#include "lvgl.h"

/* The caller owns the component scope and parent until the final step.
 * Partial widgets stay under a hidden parent. Always finish or abort. */
struct view_builder;
struct view_builder *view_begin(lv_obj_t *parent, const char *name);
int view_step(struct view_builder *b);
lv_obj_t *view_end(struct view_builder *b, bool keep);
#endif
