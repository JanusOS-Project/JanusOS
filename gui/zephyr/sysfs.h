/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Drive S:, the system files in /sys, for the rest of the gui. Implemented in sysfs.c, the
 * library janus_gui_zephyr, the only part of the gui that sees Zephyr; this header does not
 * include it.
 */
#ifndef GUI_ZEPHYR_SYSFS_H
#define GUI_ZEPHYR_SYSFS_H

#include "lvgl.h"

#include <stdbool.h>

/*
 * Register LVGL's read-only drive S:. Resource files in /user shadow those at the same
 * relative path in /sys. A file falls back to /sys only when it is absent from /user or /user
 * is not mounted; one /user has but cannot open fails the open. Directory listings merge both
 * trees, user first.
 * Reject writes and missing files.
 * Directories are listed as LVGL's own drivers list them: a directory's name with a '/' in
 * front, "." and ".." left out. Once, after lv_init(), on the gui thread. Mounts may appear later.
 */
void gui_sys_register(void);

/* Walk merged subdirectories on the resource worker. The callback borrows
 * the relative name for this call only. False cancels and closes both trees. */
bool sys_folders(const char *path, bool (*visit)(void *, const char *), void *user);

struct staged_file;
struct gui_font_stats;

/* Open a TinyTTF font through the public file interface, with a glyph
 * and bitmap cache of at most glyphs entries each. The returned font owns
 * its logical cursor until lv_tiny_ttf_destroy(). Its backing keeps an
 * entry lease on the staged file, never a request. GUI thread. */
lv_font_t *gui_sys_create_font(const char *path, int32_t size, size_t glyphs);
int gui_sys_prepare_font(const lv_font_t *font, struct staged_file **out, bool request);
bool gui_sys_collect_fonts(void);
struct staged_file *gui_sys_font_stream(const lv_font_t *font);
/* Fill the backing and page cache fields of a font statistics snapshot. */
void gui_sys_font_stats(struct gui_font_stats *out);

#endif /* GUI_ZEPHYR_SYSFS_H */
