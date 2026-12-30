// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Screenshots of a simulated screen, see shot.h.
 */
#include "shot.h"

#include <errno.h>
#include <png.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Whether (x, y) lies outside the screen's rounded corners of radius r */
static bool in_corner_mask(int x, int y, int w, int h, int r)
{
	int cx, cy, dx, dy;

	if (r <= 0)
		return false;

	cx = x < r ? r : (x >= w - r ? w - r - 1 : -1);
	cy = y < r ? r : (y >= h - r ? h - r - 1 : -1);
	if (cx < 0 || cy < 0)
		return false;

	dx = x - cx;
	dy = y - cy;
	return dx * dx + dy * dy > r * r;
}

unsigned long shot_lit(const uint16_t *fb, int w, int h, int corner)
{
	unsigned long lit = 0;

	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++)
			lit += fb[(size_t)y * w + x] != 0 && !in_corner_mask(x, y, w, h, corner);
	}
	return lit;
}

/* libpng reports errors by longjmp(), so the whole write sits behind one setjmp() */
int shot_png(const char *path, const uint16_t *fb, int w, int h, int corner)
{
	FILE *f = fopen(path, "wb");
	png_structp png = NULL;
	png_infop info = NULL;
	/* volatile: still needed after a longjmp() */
	uint8_t *volatile row = NULL;

	if (f == NULL) {
		printf("shot: cannot open %s: %s\n", path, strerror(errno));
		return -1;
	}
	png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	info = png ? png_create_info_struct(png) : NULL;
	row = malloc((size_t)w * 3);
	if (png == NULL || info == NULL || row == NULL || setjmp(png_jmpbuf(png))) {
		printf("shot: cannot write %s\n", path);
		png_destroy_write_struct(&png, &info);
		free(row);
		fclose(f);
		return -1;
	}
	png_init_io(png, f);
	png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8, PNG_COLOR_TYPE_RGB,
		     PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			uint8_t *p = &row[x * 3];
			uint16_t c = fb[(size_t)y * w + x];
			uint8_t r5 = c >> 11, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;

			/* Never shown on the device: tint dark red */
			if (in_corner_mask(x, y, w, h, corner)) {
				p[0] = 0x40;
				p[1] = 0x10;
				p[2] = 0x10;
				continue;
			}
			/* Widen to 8 bits, repeating the top bits so that full scale is 255 */
			p[0] = (uint8_t)((r5 << 3) | (r5 >> 2));
			p[1] = (uint8_t)((g6 << 2) | (g6 >> 4));
			p[2] = (uint8_t)((b5 << 3) | (b5 >> 2));
		}
		png_write_row(png, row);
	}
	png_write_end(png, NULL);
	png_destroy_write_struct(&png, &info);
	free(row);
	if (fclose(f) != 0) {
		printf("shot: cannot write %s: %s\n", path, strerror(errno));
		return -1;
	}
	printf("shot: %s, %lu lit pixels\n", path, shot_lit(fb, w, h, corner));
	return 0;
}
