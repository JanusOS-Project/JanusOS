/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The pictures of the player: the cover with round corners, and the ground of the page made from
 * it. Work on pixels alone, for any thread: no object of LVGL's is touched.
 */
#ifndef JANUS_WM_MUSIC_ART_H
#define JANUS_WM_MUSIC_ART_H

#include "lvgl.h"

#include <stddef.h>
#include <stdint.h>

/* The cover on the page, in px, and the radius of its corners */
#define ART_EDGE   168
#define ART_RADIUS 20

struct art {
	lv_draw_buf_t cover;
	/* The whole page. Without data if there is none, for a note and for want of memory */
	lv_draw_buf_t ground;
};

/*
 * Make both of a cover as the phone sends it, which may hold anything, for a page of so many px.
 * 0, or -1 for one that is no picture and without memory. Then there is nothing to free.
 */
int art_make(struct art *art, const uint8_t *jpeg, size_t size, int32_t w, int32_t h);

/* The cover of a track without one: a note on a gray tile. 0, or -1 without memory */
int art_note(struct art *art);

/* Free the pixels, if there are any. All 0 is one without */
void art_free(struct art *art);

#endif /* JANUS_WM_MUSIC_ART_H */
