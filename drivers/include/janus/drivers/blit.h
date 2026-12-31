/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Asynchronous 2D composition for kernel clients.
 *
 * A job draws into RGB565. All strides count pixels. Coordinates are
 * relative to the destination unless otherwise specified. The submitter
 * owns each buffer and every cache line overlapping the output, including
 * row gaps, until completion. The descriptor itself is borrowed only during
 * submission. A device accepts one operation at a time.
 */
#ifndef JANUS_DRIVERS_BLIT_H
#define JANUS_DRIVERS_BLIT_H

#include <zephyr/device.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Native input pixel encoding. */
enum blit_format {
	BLIT_FMT_RGB565, /**< Opaque packed RGB. */
	BLIT_FMT_ARGB8888, /**< Straight alpha in the most significant byte. */
	BLIT_FMT_A8, /**< Coverage of the supplied color. */
};

/** Destination rectangle in pixels. An all-zero rectangle selects the full output. */
struct blit_clip {
	uint16_t x, y; /**< Top left. */
	uint16_t w, h; /**< Extent. */
};

/** Foreground over a background, optionally through a destination-space mask. */
struct blit_job {
	uint16_t *dst; /**< Output and implicit background. */
	const void *src; /**< Foreground, NULL for a solid fill. */
	uint16_t w, h; /**< Output extent. */
	uint16_t stride, src_stride; /**< Destination and source pitches. */
	uint16_t color; /**< RGB565 for fills, A8 sources and a plain background. */
	uint8_t alpha; /**< Global opacity from zero to 255. */
	enum blit_format format; /**< Foreground encoding. */
	uint16_t src_w, src_h; /**< Zero selects the corresponding output extent. */
	int16_t x, y; /**< Position of the foreground. */
	int16_t pivot_x, pivot_y; /**< Transform center in source coordinates. */
	int16_t angle; /**< Clockwise tenths of a degree. */
	uint16_t scale_x, scale_y; /**< 256 is unity. Zero also selects unity. */
	struct blit_clip clip; /**< Output bounds. */
	const uint16_t *bg; /**< Optional separate RGB565 background. */
	uint16_t bg_stride; /**< Background pitch. */
	bool plain; /**< The background is the color alone: the output is written, not read. */
	const uint8_t *mask; /**< Optional A8 coverage over the entire destination. */
	uint16_t mask_stride; /**< Mask pitch. */
};

/** Hardware-cycle counts for one submission, sampled before releasing ownership. */
struct blit_timing {
	uint32_t clean_cycles; /**< Input and output clean. */
	uint32_t irq_cycles; /**< Start through completion notification. */
	uint32_t invalidate_cycles; /**< Output invalidation. */
	uint32_t wait_cycles; /**< Time spent collecting the result. */
};

/** A capability query or a job submission. */
typedef int (*blit_job_fn)(const struct device *dev, const struct blit_job *job);

/** Collection of a previously submitted job. */
typedef int (*blit_collect_fn)(const struct device *dev, bool wait, struct blit_timing *timing);

/** Device methods. Callers use the inline operations below. */
__subsystem struct blit_driver_api {
	blit_job_fn check;
	blit_job_fn submit;
	blit_collect_fn collect;
};

/**
 * @brief Check a job against this device without reserving hardware.
 * @param dev Composition device.
 * @param job Proposed operation.
 * @return Zero for supported geometry, -EINVAL for invalid buffers or
 *         -ENOTSUP for an unsupported operation.
 */
static inline int blit_check(const struct device *dev, const struct blit_job *job)
{
	return DEVICE_API_GET(blit, dev)->check(dev, job);
}

/**
 * @brief Start a job from a kernel thread.
 * @param dev Composition device.
 * @param job Valid operation, with stable and disjoint input and output buffers.
 * @return Zero on acceptance, -EBUSY if already owned or a negative errno.
 *         Only an accepted operation requires collection.
 */
static inline int blit_submit(const struct device *dev, const struct blit_job *job)
{
	return DEVICE_API_GET(blit, dev)->submit(dev, job);
}

/**
 * @brief Consume the completion from the submitting thread.
 * @param dev Composition device.
 * @param wait Wait up to the driver's deadline if true, otherwise poll.
 * @param timing Optional per-operation cycle counters.
 * @return Zero on success, -EAGAIN if pending, -EPERM for another owner,
 *         -ETIMEDOUT after recovery or a negative errno. A failed transfer
 *         can leave partial output. Never blend over it a second time.
 */
static inline int blit_collect(const struct device *dev, bool wait, struct blit_timing *timing)
{
	return DEVICE_API_GET(blit, dev)->collect(dev, wait, timing);
}

#ifdef __cplusplus
}
#endif

#endif /* JANUS_DRIVERS_BLIT_H */
