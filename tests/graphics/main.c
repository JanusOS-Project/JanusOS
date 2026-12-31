// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The submission and dry-run paths share this validator. No DMA on QEMU.
 */
#include "transform.h"
#include "selection.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;

static void expect(const struct blit_job *job, int result, int line)
{
	if (epic_validate(job) != result) {
		printf("geometry mismatch at %d\n", line);
		failures++;
	}
}

#define CHECK(job, result) expect(job, result, __LINE__)

static void check_window(bool ok, int line)
{
	if (!ok) {
		printf("window mismatch at %d\n", line);
		failures++;
	}
}

#define WINDOW(x) check_window((x), __LINE__)

static void selection(void)
{
	uint16_t pixel;
	struct blit_job j = { .w = 64, .h = 64, .alpha = 255 };

	WINDOW(worthwhile(&j, 64, true));
	WINDOW(!worthwhile(&j, 65, true));
	WINDOW(!worthwhile(&j, 64, false));
	j.w = j.h = 81;
	WINDOW(!worthwhile(&j, 81, false));
	j.alpha = 120;
	WINDOW(!worthwhile(&j, 81, true));
	j.src = &pixel;
	j.scale_x = j.scale_y = 256;
	j.src_stride = j.src_w = j.src_h = 128;
	WINDOW(worthwhile(&j, 81, false));
	WINDOW(!worthwhile(&j, 649, false));
	j.alpha = 255;
	WINDOW(!worthwhile(&j, 81, true));
	j.w = j.h = 96;
	WINDOW(worthwhile(&j, 96, true));
	j.angle = -900;
	WINDOW(worthwhile(&j, 96, false));
	j.angle = 1800;
	WINDOW(!worthwhile(&j, 96, false));
	j.w = j.h = 64;
	j.pivot_x = j.pivot_y = 64;
	j.angle = -450;
	WINDOW(!worthwhile(&j, 128, false));
	j.x = j.y = -32;
	WINDOW(worthwhile(&j, 128, false));
	j.src_stride = 225;
	WINDOW(!worthwhile(&j, 128, false));
	j.angle = 0;
	j.scale_x = j.scale_y = 144;
	j.w = j.h = 16;
	WINDOW(worthwhile(&j, 192, false));
	WINDOW(!worthwhile(&j, 193, false));
	j.w--;
	WINDOW(!worthwhile(&j, 16, false));
}

static void placement(void)
{
	static uint16_t destination[64 * 64], src[48 * 48];
	struct blit_job j = { .dst = destination,
			      .w = 64,
			      .h = 64,
			      .stride = 64,
			      .src = src,
			      .src_w = 48,
			      .src_h = 48,
			      .src_stride = 48,
			      .alpha = 255,
			      .pivot_x = 24,
			      .pivot_y = 24 };
	const struct blit_clip clip = { 3, 7, 50, 48 };
	struct epic_window w;

	WINDOW(epic_window_prepare(&j, &clip, &w) == 0 && w.visible);
	WINDOW(w.x.first == 0 && w.x.last == 44 && w.x.phase == 3 * 65536);
	WINDOW(w.y.first == 0 && w.y.last == 40 && w.y.phase == 7 * 65536);
	j.x = 60;
	WINDOW(epic_window_prepare(&j, &clip, &w) == 0 && !w.visible);
	j.x = -3;
	j.scale_x = 128;
	j.scale_y = 512;
	WINDOW(epic_window_prepare(&j, &clip, &w) == 0 && w.visible);
	WINDOW(w.x.first == 6 && w.x.last == 29 && w.x.phase == 0);
	WINDOW(w.y.first == 0 && w.y.last == 47 && w.y.phase == 31 * 32768);
	for (int a = -3600; a <= 3600; a += 5) {
		j.angle = a;
		WINDOW(epic_window_prepare(&j, &clip, &w) == 0 && w.visible);
		WINDOW(w.x.first <= w.x.last && w.x.last < clip.w);
		WINDOW(w.y.first <= w.y.last && w.y.last < clip.h);
		WINDOW(w.x.step == 131072 && w.y.step == 32768);
		WINDOW(w.x.phase <= w.x.extent * 65536U && w.y.phase <= w.y.extent * 65536U);
		WINDOW(w.sine <= 4095 && w.cosine <= 4095);
	}
	j.angle = -900;
	WINDOW(epic_window_prepare(&j, &clip, &w) == 0 && w.sine == 4095 && !w.cosine);
	WINDOW(w.degrees == 271);
	j.pivot_x = -1023;
	j.pivot_y = -1023;
	j.angle = 1800;
	WINDOW(epic_window_prepare(&j, &clip, &w) == -ENOTSUP);
}

int main(void)
{
	static uint16_t pixels[512] __aligned(32);
	struct blit_job j = { .dst = pixels, .w = 8, .h = 8, .stride = 12, .alpha = 255 };

	placement();
	selection();
	CHECK(NULL, -EINVAL);
	CHECK(&j, 0);
	j.clip = (struct blit_clip){ 3, 4, 5, 4 };
	CHECK(&j, 0);
	j.clip.x++;
	CHECK(&j, -EINVAL);
	j.clip = (struct blit_clip){ 0 };
	j.src = j.dst;
	j.src_stride = 8;
	CHECK(&j, -EINVAL);
	j.src = &pixels[91];
	CHECK(&j, -EINVAL);
	j.src = &pixels[92];
	CHECK(&j, 0);
	j.format = BLIT_FMT_ARGB8888;
	CHECK(&j, 0);
	j.src_stride = 2048;
	CHECK(&j, -EINVAL);
	j.src_stride = 8;
	j.src = &pixels[93];
	CHECK(&j, -EINVAL);
	j.src = &pixels[96];
	j.scale_x = 24;
	CHECK(&j, -EINVAL);
	j.scale_x = 25;
	CHECK(&j, 0);
	j.pivot_y = 1024;
	CHECK(&j, -EINVAL);
	j.pivot_y = -1023;
	j.mask = (const uint8_t *)&pixels[320];
	j.mask_stride = 12;
	CHECK(&j, 0);
	j.bg = j.dst;
	j.bg_stride = 8;
	CHECK(&j, -EINVAL);
	j.bg = &pixels[400];
	CHECK(&j, 0);
	j.mask = (const uint8_t *)j.dst + 3;
	CHECK(&j, -EINVAL);
	j.mask = NULL;
	/* A plain background is all of it, and takes the color */
	j.plain = true;
	CHECK(&j, -EINVAL);
	j.bg = NULL;
	CHECK(&j, 0);
	j.alpha = 8;
	CHECK(&j, 0);
	j.format = BLIT_FMT_RGB565;
	CHECK(&j, 0);
	j.mask = (const uint8_t *)&pixels[320];
	CHECK(&j, -EINVAL);
	j.mask = NULL;
	j.format = BLIT_FMT_A8;
	CHECK(&j, -EINVAL);
	j = (struct blit_job){ .dst = pixels, .w = 8, .h = 8, .stride = 12, .plain = true };
	CHECK(&j, -EINVAL);
	j.plain = false;
	CHECK(&j, 0);
	j.dst = (uint16_t *)(UINTPTR_MAX - 15);
	CHECK(&j, -EINVAL);
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}
