/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Ordered power transitions for screen inputs, panel and dedicated bus.
 */

#ifndef JANUS_DISPLAY_PM_H
#define JANUS_DISPLAY_PM_H

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/pm/device.h>
#include <zephyr/pm/device_runtime.h>

/* The worker owns the ordered list. A failed action leaves the cursor
 * on the failing device, so reversing direction never repeats a rail. */
struct display_pm {
	const struct device *const *devices;
	size_t count;
	size_t suspended;
};

static inline int display_pm_to(struct display_pm *state, size_t target)
{
	if (target > state->count)
		return -EINVAL;
	while (state->suspended != target) {
		bool suspend = state->suspended < target;
		size_t index = suspend ? state->suspended : state->suspended - 1;
		const struct device *dev = state->devices[index];
		int rc;

		if (!device_is_ready(dev))
			return -ENODEV;
		if (pm_device_runtime_is_enabled(dev)) {
			rc = suspend ? pm_device_runtime_put(dev) : pm_device_runtime_get(dev);
			if (rc)
				return rc;
		} else {
			rc = pm_device_action_run(dev, suspend ? PM_DEVICE_ACTION_SUSPEND :
								 PM_DEVICE_ACTION_RESUME);
			if (rc && rc != -EALREADY)
				return rc;
		}
		state->suspended = suspend ? index + 1 : index;
	}
	return 0;
}

#endif
