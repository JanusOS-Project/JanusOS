/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Pictures that code makes, for pages to show: a page names one, and shows it while there
 * is one.
 *
 * @code
 * <Picture name="music.cover" x="121" y="82" width="168" height="168" scaleBind="player.scale"/>
 * @endcode
 *
 * It is drawn in the middle of the element. The integer that @c scaleBind names is its size in
 * percent, to which it goes by a spring. Nothing is drawn while neither changes.
 */
#ifndef GUI_PICTURE_H
#define GUI_PICTURE_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Give every page the picture of a name, those there are and those to come.
 *
 * On the GUI thread.
 *
 * @param name  Its name, at most 23 characters, that of the element. There are 4 in all.
 * @param image The picture, kept until the next call: only after that may its pixels change or go.
 *              NULL for none.
 * @return 0, or -1 for one name too many or too long, and without memory.
 */
int gui_picture_set(const char *name, const lv_draw_buf_t *image);

#ifdef __cplusplus
}
#endif

#endif /* GUI_PICTURE_H */
