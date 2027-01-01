/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the groups that go through Settings' pages share, on the runner (test_settings.c).
 */
#ifndef TESTS_WM_SETTINGS_PAGES_H
#define TESTS_WM_SETTINGS_PAGES_H

#include "harness.h"

/* The watch's panel, which the pages are laid out for: the display's size in these groups */
#define PANEL_W 410
#define PANEL_H 494
/* An animation can finish on the next LVGL tick, driven every 5 ms */
#define SLIDE_MARGIN_MS (LV_DEF_REFR_PERIOD + 5)

/* The object of that name on the page; without one the test fails, and it is NULL */
lv_obj_t *part(lv_obj_t *page, const char *name);
/* The label of that name shows text, inside the entry it is in and the page's width */
void shows(lv_obj_t *page, const char *name, const char *text, unsigned int line);
/* A finger's tap in the middle of the control of that name */
void tap(lv_obj_t *page, const char *name);
/* A page's box, once its row, of the same name, has been brought into view and tapped on the page
 * from, and it has slid in over that; NULL if it did not */
lv_obj_t *open_page(lv_obj_t *from, const char *name);
/* The chevron and the title are one control at least 44 px high, which closes the page, logged, and
 * under is in front again */
void go_back(lv_obj_t *under, lv_obj_t *page, const char *closed);
/* The notice's text, once it is there, or none after half a second (NULL); and it goes */
void noticed(const char *text, unsigned int line);

#endif /* TESTS_WM_SETTINGS_PAGES_H */
