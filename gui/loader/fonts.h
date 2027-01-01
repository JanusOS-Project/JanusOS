/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Shared font faces and the font views labels use. GUI thread only.
 *
 * A face is one TinyTTF instance for one S: file, resource revision and pixel size, shared by
 * every page and view that names them. It keeps its natural metrics, its glyph and bitmap
 * caches and a cache of pair metrics in front of them. It never gets a fallback pointer and its
 * metrics are never rewritten. A face no view or page references is idle: it is kept for reuse
 * up to CONFIG_JANUS_FONT_IDLE_FACES, least recently used destroyed first, and destroyed as
 * soon as it is idle if its resource revision is no longer current. Destroying a face closes
 * its S: cursor, and with the last cursor its backing's entry lease on the staged file.
 *
 * A view is the lv_font_t a label uses: an ordered list of faces. It has no fallback; its lookup
 * asks each face in order. Its line box is the envelope of its faces: base_line =
 * max(base_line), ascent = max(line_height - base_line), line_height = ascent + base_line, so a
 * glyph of a later face keeps the line's height and baseline and is not clipped. The rest of its
 * metrics are the first face's. Views with the same faces in the same order are one view,
 * reference counted, destroyed when the last reference goes. A view keeps a reference on each
 * of its faces.
 */
#ifndef GUI_LOADER_FONTS_H
#define GUI_LOADER_FONTS_H

#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

/* Most faces in one view. The answering face's index is kept in bits 24..31 of a glyph's
 * gid.index; TrueType glyph ids take 16 bits. */
#define FONT_VIEW_FACES 8

struct font_face;

/* Take a reference to the face for an S: path at the current resource revision and this pixel
 * size, creating it on first use. NULL if the file does not open as TrueType or memory runs out. */
struct font_face *font_face_get(const char *path, int32_t size);
/* Drop a reference. The last makes the face idle. NULL is ignored. */
void font_face_put(struct font_face *face);
/* The face's TinyTTF font, valid while a reference is held. */
const lv_font_t *font_face_font(const struct font_face *face);

/* Take a reference to the view of these faces, in this order. Duplicate faces are allowed but
 * answer nothing new. The view takes its own face references, so the caller's may go. NULL for
 * no faces, more than FONT_VIEW_FACES or no memory. */
const lv_font_t *font_view_get(struct font_face *const *faces, unsigned count);
/* Drop a reference to a view. The last destroys it and drops its faces. Fonts that are not
 * views, and NULL, are ignored. */
void font_view_put(const lv_font_t *view);
/* The number of faces of a view, 0 for any other font. */
unsigned font_view_faces(const lv_font_t *font);
/* Face index of a view, or NULL past the end. */
const lv_font_t *font_view_face(const lv_font_t *view, unsigned index);

/* Destroy idle faces of an older resource revision. Cheap while the revision is unchanged:
 * the GUI calls it every turn. */
void font_collect(void);
/* Destroy every idle face now, counted as evicted: their caches and staged files go, with the
 * outline sets that no page uses. */
void font_trim(void);

#endif /* GUI_LOADER_FONTS_H */
