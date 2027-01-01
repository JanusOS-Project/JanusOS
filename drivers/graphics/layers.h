/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Program one RGB565 canvas, a plain or an RGB565 base, and a transformed
 * foreground with optional destination-space coverage. Only called while
 * the composition clock is owned and the engine is idle.
 */
#ifndef JANUS_EPIC_LAYERS_H
#define JANUS_EPIC_LAYERS_H

#include <soc.h>
#include "transform.h"

static inline uint32_t pair(unsigned x, unsigned y)
{
	return x | (y << 16);
}

static inline uint32_t expand(uint16_t rgb)
{
	return ((rgb & 0xf800U) << 8) | ((rgb & 0x07e0U) << 5) | ((rgb & 31U) << 3);
}

static inline void configure_video(EPIC_TypeDef *e, const struct blit_job *j,
				   const struct epic_window *win)
{
	const struct epic_axis *x = &win->x, *y = &win->y;
	unsigned bpp = pixel_size(j->format);
	unsigned width = j->src_stride * bpp;
	unsigned w = j->src_w ? j->src_w : j->w, h = j->src_h ? j->src_h : j->h;
	uint32_t u = x->phase, v = y->phase;
	uintptr_t source = (uintptr_t)j->src;
	uint32_t config = EPIC_VL_CFG_ACTIVE | FIELD_PREP(EPIC_VL_CFG_WIDTH, width) |
			  FIELD_PREP(EPIC_VL_CFG_BLEND_DEPTH, 1) |
			  FIELD_PREP(EPIC_VL_CFG_ALPHA, j->alpha);

	switch (j->format) {
	case BLIT_FMT_RGB565:
		config |= EPIC_VL_CFG_FMT_RGB565 | EPIC_VL_CFG_ALPHA_SEL;
		break;
	case BLIT_FMT_ARGB8888:
		config |= EPIC_VL_CFG_FMT_ARGB8888;
		break;
	case BLIT_FMT_A8:
		config |= EPIC_VL_CFG_FMT_A8;
		e->VL_FILL = expand(j->color);
		break;
	}
	if (j->format != BLIT_FMT_RGB565 && j->alpha != 255)
		config |= EPIC_VL_CFG_ALPHA_BLEND;

	/* A cropped source must start on the first sampled row and column.
	 * Keep only the subpixel remainder in the scaler. Rotated jobs
	 * retain the original plane and address until rotation is complete. */
	if (!win->degrees) {
		source += (v >> 16) * width + (u >> 16) * bpp;
		w -= u >> 16;
		h -= v >> 16;
		u &= UINT16_MAX;
		v &= UINT16_MAX;
		if (x->step == 65536)
			w = x->last - x->first + 1;
		if (y->step == 65536)
			h = y->last - y->first + 1;
	}
	e->VL_SRC = source;
	e->VL_TL_POS = pair(x->first, y->first);
	e->VL_BR_POS = pair(x->last, y->last);
	e->VL_EXTENTS = pair(h - 1, w - 1);
	e->VL_ROT = EPIC_VL_ROT_CALC_CLR;
	if (win->degrees) {
		e->VL_MISC_CFG = EPIC_VL_MISC_CFG_DEG_FORCE |
				 FIELD_PREP(EPIC_VL_MISC_CFG_SIN_FORCE_VALUE, win->sine) |
				 FIELD_PREP(EPIC_VL_MISC_CFG_COS_FORCE_VALUE, win->cosine);
		e->VL_ROT = FIELD_PREP(EPIC_VL_ROT_ROT_DEG, win->degrees);
		e->VL_ROT_M_CFG1 = EPIC_VL_ROT_M_CFG1_M_MODE | pair(y->extent, x->extent);
		e->VL_ROT_M_CFG2 = pair(x->pivot, y->pivot);
		e->VL_ROT_M_CFG3 = pair(x->origin, y->origin);
	} else {
		e->VL_MISC_CFG = 0;
		e->VL_ROT_M_CFG1 = 0;
		e->VL_ROT = 0;
	}
	e->VL_SCALE_INIT_CFG1 = u;
	e->VL_SCALE_INIT_CFG2 = v;
	e->VL_SCALE_RATIO_H = x->step;
	e->VL_SCALE_RATIO_V = y->step;
	e->VL_CFG = config;
}

static inline void configure_canvas(EPIC_TypeDef *e, const struct blit_job *j,
				    const struct blit_clip *clip, const struct epic_window *win,
				    uint16_t *out)
{
	uint32_t end = pair(clip->w - 1, clip->h - 1);

	e->VL_CFG = 0;
	e->L0_CFG = 0;
	e->MASK_CFG = 0;
	e->CANVAS_TL_POS = 0;
	e->CANVAS_BR_POS = end;
	e->CANVAS_BG = 0;
	e->AHB_CTRL = EPIC_AHB_CTRL_DEST_RAM | EPIC_AHB_CTRL_O_FMT_RGB565;
	e->AHB_MEM = (uintptr_t)out;
	e->AHB_STRIDE = (j->stride - clip->w) * 2U;
	if (!j->src) {
		e->CANVAS_BG = expand(j->color);
		if (j->alpha < 255) {
			/* Sample the old pixels over the fill color. The global
			 * coverage multiplier is in units of 1/256. */
			struct blit_job prior = { .src = out,
						  .src_w = clip->w,
						  .src_h = clip->h,
						  .src_stride = j->stride,
						  .alpha = 256U - j->alpha };
			struct epic_window cover = {
				.x = { .step = 65536, .last = clip->w - 1 },
				.y = { .step = 65536, .last = clip->h - 1 },
			};

			configure_video(e, &prior, &cover);
		}
		return;
	}

	if (j->plain) {
		e->CANVAS_BG = expand(j->color);
	} else {
		e->L0_TL_POS = 0;
		e->L0_BR_POS = end;
		e->L0_SRC = j->bg ? (uintptr_t)(j->bg + clip->y * j->bg_stride + clip->x) :
				    (uintptr_t)out;
		e->L0_CFG = EPIC_L0_CFG_ACTIVE | EPIC_L0_CFG_ALPHA_SEL | EPIC_L0_CFG_FMT_RGB565 |
			    FIELD_PREP(EPIC_L0_CFG_ALPHA, 255) |
			    FIELD_PREP(EPIC_L0_CFG_WIDTH, 2U * (j->bg ? j->bg_stride : j->stride));
	}

	if (!win->visible)
		return;
	configure_video(e, j, win);
	if (j->mask) {
		e->MASK_TL_POS = 0;
		e->MASK_BR_POS = end;
		e->MASK_SRC = (uintptr_t)(j->mask + clip->y * j->mask_stride + clip->x);
		e->MASK_CFG = EPIC_MASK_CFG_ACTIVE | EPIC_MASK_CFG_VL_MASK_EN |
			      FIELD_PREP(EPIC_MASK_CFG_WIDTH, j->mask_stride);
	}
}

#endif /* JANUS_EPIC_LAYERS_H */
