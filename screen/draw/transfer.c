// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A private band preserves the original background on timeout. Only
 * idempotent writes with full cache-line ownership bypass staging.
 */
#include "screen/epic.h"
#include "selection.h"
#include "transfer.h"
#include "trace/ui.h"
#include "trace/usage.h"

#include <zephyr/devicetree.h>
#include <errno.h>
#include <string.h>

static const struct device *const blitter = DEVICE_DT_GET(DT_CHOSEN(janus_blitter));

#define TILE	  DT_CHOSEN(janus_blit_scratch)
#define CAPACITY  (DT_REG_SIZE(TILE) / sizeof(uint16_t))
#define TILE_DATA ((uint16_t *)DT_REG_ADDR(TILE))

BUILD_ASSERT(CAPACITY >= 1024 && DT_REG_ADDR(TILE) % CONFIG_DCACHE_LINE_SIZE == 0);

bool draw_band_ready(void)
{
	if (!device_is_ready(blitter))
		return false;
	usage_add(USAGE_GPU_US, 0);
	return true;
}

void *draw_band_memory(size_t *size)
{
	*size = DT_REG_SIZE(TILE);
	return TILE_DATA;
}

static void copy_rows(uint16_t *dst, unsigned dp, const uint16_t *src, unsigned sp, unsigned w,
		      unsigned h)
{
	for (unsigned y = 0; y < h; y++)
		memcpy(dst + y * dp, src + y * sp, w * 2);
}

#ifdef CONFIG_JANUS_EPIC_DRAW_TEST
static unsigned fault_stripe;

void epic_draw_fail_second(void)
{
	fault_stripe = 2;
}
#endif

int draw_band_start(struct draw_band *p)
{
	struct blit_job j = p->job;
	uint32_t stamp = ui_trace_begin();
	int rc;

#ifdef CONFIG_JANUS_EPIC_DRAW_TEST
	if (fault_stripe) {
		if (!--fault_stripe)
			return -EIO;
		j.h /= 2;
	}
#endif
	if (!p->direct) {
		if (j.h > CAPACITY / j.w)
			j.h = CAPACITY / j.w;
		if (j.src && !opaque(&j)) {
			j.bg = j.dst;
			j.bg_stride = j.stride;
		} else if (!j.src && j.alpha != 255) {
			copy_rows(TILE_DATA, j.w, j.dst, j.stride, j.w, j.h);
		}
		j.dst = TILE_DATA;
		j.stride = j.w;
	}
	if (j.src && !transformed(&j)) {
		unsigned bpp = j.format == BLIT_FMT_RGB565   ? 2 :
			       j.format == BLIT_FMT_ARGB8888 ? 4 :
							       1;
		if (j.x > 0 || j.y > 0 || j.w - j.x > j.src_w || j.h - j.y > j.src_h)
			return -EINVAL;
		j.src = (const uint8_t *)j.src + ((-j.y) * j.src_stride - j.x) * bpp;
		j.x = j.y = 0;
		j.src_w = j.w;
		j.src_h = j.h;
	}
	p->rows = j.h;
	p->stamp = stamp;
	rc = blit_submit(blitter, &j);
	ui_trace_end(UI_EPIC_SUBMIT, stamp, j.w * j.h);
	return rc;
}

int draw_band_collect(struct draw_band *p, bool wait)
{
	struct blit_job *j = &p->job;
	uint32_t stamp = ui_trace_begin();
	unsigned pixels = j->w * p->rows;
	struct blit_timing timing = { 0 };
	int rc = blit_collect(blitter, wait, IS_ENABLED(CONFIG_JANUS_USAGE) ? &timing : NULL);

	if (rc == -EAGAIN)
		return rc;
	if (IS_ENABLED(CONFIG_JANUS_USAGE))
		usage_add(USAGE_GPU_US, k_cyc_to_us_floor32(timing.irq_cycles));
	ui_trace_end(UI_EPIC_WAIT, stamp, pixels);
	if (rc)
		return rc;
	if (!p->direct) {
		stamp = ui_trace_begin();
		copy_rows(j->dst, j->stride, TILE_DATA, j->w, j->w, p->rows);
		ui_trace_end(UI_EPIC_COPY, stamp, pixels);
	}
	ui_trace_end(UI_EPIC_DONE, p->stamp, pixels);
	return 0;
}
