/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Apply a frame's brightness through the Zephyr display API.
 */

#ifndef JANUS_SCREEN_LIGHT_H
#define JANUS_SCREEN_LIGHT_H

#include <errno.h>
#include <zephyr/drivers/display.h>

/* Zero in a frame means that the firmware has no brightness preference.
 * Even the lowest slider position keeps the controls visible. */
static inline uint8_t screen_level(uint8_t percent)
{
	return (CLAMP(percent, 1U, 100U) * UINT8_MAX + 50U) / 100U;
}

struct screen_light {
	uint8_t applied;
	uint8_t failed;
};

/* Owned by the display worker. Retry a failed adjustment on the next
 * frame. Report once per target and allow a new attempt on each reveal. */
static inline int screen_light_apply(struct screen_light *light, const struct device *dev,
				     uint8_t level, bool reveal)
{
	int rc;

	if (!level || (!reveal && light->applied == level))
		return 0;
	rc = display_set_brightness(dev, level);
	if (rc == -ENOSYS || rc == -ENOTSUP)
		rc = 0;
	if (!rc) {
		light->applied = level;
		light->failed = 0;
	} else {
		light->applied = 0;
		if (!reveal && light->failed == level)
			return 0;
		light->failed = level;
	}
	return rc;
}

/* What a panel that is on shines at, in percent: all it can without a preference */
static inline uint8_t screen_light_percent(const struct screen_light *light)
{
	return light->applied ? MAX((light->applied * 100U + 127U) / UINT8_MAX, 1U) : 100U;
}

#endif
