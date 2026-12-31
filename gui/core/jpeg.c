// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A JPEG from outside (gui/jpeg.h), by TJpgDec (cmake/tjpgd.cmake). It reads its input through a
 * function, works in memory that it is given once, and gives rectangles within the size that the
 * file names: with that checked before the first one, nothing in the file moves a pixel out of the
 * caller's picture.
 */
/* Its header has nothing without LVGL's option for it, which the renderer is built without */
#define LV_USE_TJPGD 1

#include "gui/jpeg.h"

#include "osal/mem.h"
#include "src/libs/tjpgd/tjpgd.h"

#include <string.h>

/* Its input, the tables and the blocks it has in hand: 3,992 bytes at most for a file that gives
 * each table once, of four for the quantization and two of each kind for the codes */
#define POOL 4096

struct job {
	const uint8_t *data;
	size_t left;
	struct gui_jpeg *out;
};

/* With to NULL the bytes are passed over */
static size_t give(JDEC *jd, uint8_t *to, size_t size)
{
	struct job *j = jd->device;

	if (size > j->left)
		size = j->left;
	if (to != NULL)
		memcpy(to, j->data, size);
	j->data += size;
	j->left -= size;
	return size;
}

static int take(JDEC *jd, void *pixels, JRECT *r)
{
	const struct gui_jpeg *out = ((struct job *)jd->device)->out;
	const size_t row = (size_t)(r->right - r->left + 1) * GUI_JPEG_PIXEL;
	const uint8_t *from = pixels;

	for (unsigned int y = r->top; y <= r->bottom; y++, from += row)
		memcpy(out->pixels + ((size_t)y * out->w + r->left) * GUI_JPEG_PIXEL, from, row);
	return 1;
}

int gui_jpeg_decode(struct gui_jpeg *out, const uint8_t *data, size_t size)
{
	struct job job = { data, size, out };
	void *pool = osal_malloc(POOL);
	JDEC jd;
	int rc = -1;

	if (pool == NULL)
		return -1;
	/* A segment shorter than it should be is read to its usual end */
	memset(pool, 0, POOL);
	if (jd_prepare(&jd, give, pool, POOL, &job) == JDR_OK && jd.width <= out->max_w &&
	    jd.height <= out->max_h) {
		out->w = jd.width;
		out->h = jd.height;
		rc = jd_decomp(&jd, take, 0) == JDR_OK ? 0 : -1;
	}
	osal_free(pool);
	return rc;
}
