/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system's signs over a watch face: something goes on, and a tap opens the destination that has
 * to do with it (docs/architecture/window-management.md, "Signs on the face"). Which there are, and
 * when each shows, is all in S:system/signs.xml. GUI thread only.
 */
#ifndef JANUS_WM_FACE_SIGNS_H
#define JANUS_WM_FACE_SIGNS_H

#include "lvgl.h"

/* Have them over the face in this view, once their page is read. A face is there without them */
void signs_show(lv_obj_t *view);
/* Before the view goes */
void signs_drop(void);
/* Another face has been built in the view: they lie over that, too */
void signs_raise(void);

#endif /* JANUS_WM_FACE_SIGNS_H */
