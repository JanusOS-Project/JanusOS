/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of gui/core share. Private to the gui.
 */
#ifndef GUI_CORE_CORE_H
#define GUI_CORE_CORE_H

#include "lvgl.h"

/* The display gui_init() was given */
lv_display_t *gui_display(void);

void snapshot_init(void);
/* Elements of pages: a picture that code makes (gui/picture.h), something that comes and goes, and
 * a line of text that runs (widgets/). Each 0, or -1 */
int picture_init(void);
int fade_init(void);
int marquee_init(void);
/* The Breath element of pages (widgets/flower.c). 0, or -1 */
int flower_init(void);
/* The Heart element of pages (widgets/heart.c). 0, or -1 */
int heart_init(void);
/* Follow what disp is to draw again, for the picture of a list that scrolls (gui/scroll.h) */
void scroll_init(lv_display_t *disp);

/* Follow what disp is to draw again, for the pictures of pages at rest (gui/still.h) */
void still_init(lv_display_t *disp);

/* How many motions are under way, each an animation of LVGL's (gui/motion.h) */
unsigned int motion_count(void);

/* Whether they stand still, by gui_motion_hold(). What has an animation of its own does, too */
bool motion_held(void);

/* Whether the screen is off, or shows the time alone: nothing of the pages is seen */
bool gui_dark(void);

/* Have disp's frames step the animations as they begin, and gui_after_frame() hear of their end */
void frame_init(lv_display_t *disp);

/* The recovery screen's icon, built in (recovery_icon.c) */
extern const lv_image_dsc_t recovery_icon;

#endif /* GUI_CORE_CORE_H */
