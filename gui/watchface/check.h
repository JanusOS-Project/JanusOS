/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Incremental watch face validation state machine. Private to watchface/;
 * GUI thread only.
 */
#ifndef GUI_WATCHFACE_CHECK_H
#define GUI_WATCHFACE_CHECK_H

#include "watchface/watchface.h"

#include <stdbool.h>

/* Whether a face has already been judged by validation or a live build. */
bool watchface_tried(const char *name);

/* Record whether name builds. Returns false on allocation failure. */
bool watchface_judge(const char *name, bool builds, bool txt);

/* True when name is the stored boot face and no active face exists yet. */
bool watchface_skip_for_boot(const char *name);

/* True when name is already registered or a free component slot exists. */
bool watchface_has_component(const char *name);

/*
 * Register name (from catalog metadata) and open an incremental view_builder
 * under parent without altering visible state, clock or language context.
 * Returns 0 on success, -1 on permanent registration failure, or -2 on
 * temporary component exhaustion or allocation failure.
 */
int watchface_check_begin(struct face_build *job, lv_obj_t *parent, const char *name, bool *txt);

/*
 * Advance one view_step() of an active validation build.
 * Returns 0 to continue, 1 when the tree completed with zero warnings,
 * or -1 on build error or warning.
 */
int watchface_check_step(struct face_build *job);

/* Discard an active validation build, release its component and sync bindings. */
void watchface_check_finish(struct face_build *job);

/* True while incremental validation holds a preload lease or active build. */
bool watchface_check_active(void);

#endif /* GUI_WATCHFACE_CHECK_H */
