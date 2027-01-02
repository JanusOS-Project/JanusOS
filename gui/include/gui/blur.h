/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief A picture made soft and dark, as the ground behind something else.
 *
 * The result is a picture of its own that is only copied from then on, see "The blurred ground" in
 * docs/architecture/control-center.md. It is made in steps, each well below the 8 ms that a step on
 * the GUI thread may take, from @ref gui_schedule or @ref gui_defer:
 *
 * @code
 * static struct gui_blur_job job;
 *
 * static void step(void *owner)
 * {
 *	int rc = gui_blur_step(&job);
 *
 *	if (!rc)
 *		gui_schedule(step, owner, true);
 *	else if (rc > 0)
 *		lv_image_set_src(ground, &picture);
 * }
 *
 *	gui_blur_start(&job, &screen, &picture, &(struct gui_blur_look){ 22, 128, 346 });
 *	gui_schedule(step, &job, true);
 * @endcode
 *
 * A job touches nothing but its two pictures and memory of its own, no object of LVGL's. A thread
 * that has them for itself may run all of its steps in a loop.
 */
#ifndef GUI_BLUR_H
#define GUI_BLUR_H

#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The largest gui_blur_look::radius. */
#define GUI_BLUR_RADIUS_MAX 120

/** How soft, how light and how colourful the result is. */
struct gui_blur_look {
	/**
	 * How far a point spreads, in pixels of the result: the standard deviation, as that of
	 * blur() in CSS. At most #GUI_BLUR_RADIUS_MAX. The result is enlarged from an eighth of
	 * its size, which alone softens as much as a radius of 4, and four pixels of a row have one
	 * colour each time: below 12 the edges of the source show steps.
	 */
	uint16_t radius;
	/** What is left of the light, of 256: 128 is half of it. At most 256. */
	uint16_t light;
	/** Strength of the colours, of 256: 0 is gray, 256 as they are. At most 1024. */
	uint16_t colour;
};

/** A picture on its way. Zero-initialize it. All of it is private. */
struct gui_blur_job {
	const lv_draw_buf_t *src;
	lv_draw_buf_t *dst;
	struct gui_blur_look look;
	struct gui_blur_work *work;
	uint16_t row;
	uint8_t stage;
};

/**
 * @brief Begin to make a soft picture.
 *
 * Both are RGB565 with any stride and any size from a pixel on. The result shows the middle of the
 * source, as much of it as has the result's shape, over all of it: nothing is distorted, and no
 * edge gets dark. Its light changes gradually, by a pattern of two neighbouring colours where
 * RGB565 has none between.
 * @param job Zero-initialized or finished job. One that is on its way is given up.
 * @param src Kept, with its pixels unchanged, until gui_blur_soft() or the job is over.
 * @param dst Kept until the job is over. Its pixels are undefined until then.
 * @param look Copied.
 * @return Zero, or -1 for a picture of another format, a look out of range or no memory: about
 *         20 KB are used for a result of the size of the screen while the job runs.
 */
int gui_blur_start(struct gui_blur_job *job, const lv_draw_buf_t *src, lv_draw_buf_t *dst,
		   const struct gui_blur_look *look);
/**
 * @brief Do a part of the work.
 * @param job Job that has begun.
 * @return 1 once the result is complete and the job's memory is free, 0 while there is more to do,
 *         -1 without a job.
 */
int gui_blur_step(struct gui_blur_job *job);
/**
 * @brief Tell whether the soft picture is there but for its size.
 *
 * The source is not needed from then on, and what is left is to enlarge it, which is most of the
 * work. gui_blur_step() goes on with that, from the top down, or gui_blur_rows() does, for whoever
 * shows the upper part first.
 * @param job Any job.
 * @return Also false for a job that is over.
 */
bool gui_blur_soft(const struct gui_blur_job *job);
/**
 * @brief Do as much of the work as some rows of the result need.
 * @param job Job for which gui_blur_soft() is true.
 * @param rows How many rows from the top are to be done; those that are cost nothing.
 * @return As for gui_blur_step().
 */
int gui_blur_rows(struct gui_blur_job *job, int32_t rows);
/**
 * @brief Give up a job and its memory.
 * @param job Any job, also one that is over.
 */
void gui_blur_cancel(struct gui_blur_job *job);

#ifdef __cplusplus
}
#endif

#endif /* GUI_BLUR_H */
