/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Zephyr's sensor interface as far as the motion collector uses it, for the host: see
 * replay_tool.c. A value holds mg, whole, in place of m/s2.
 */
#ifndef REPLAY_ZEPHYR_SENSOR_H
#define REPLAY_ZEPHYR_SENSOR_H

#include <stdbool.h>
#include <stdint.h>

struct device {
	int unused;
};
extern const struct device replay_accel;
#define DT_ALIAS(name)	    name
#define DEVICE_DT_GET(node) (&replay_accel)

enum sensor_channel {
	SENSOR_CHAN_ACCEL_XYZ,
};

enum sensor_trigger_type {
	SENSOR_TRIG_FIFO_WATERMARK,
	SENSOR_TRIG_MOTION,
};

enum sensor_attribute {
	SENSOR_ATTR_SAMPLING_FREQUENCY,
	SENSOR_ATTR_BATCH_DURATION,
};

struct sensor_value {
	int32_t val1, val2;
};

struct sensor_trigger {
	enum sensor_trigger_type type;
	enum sensor_channel chan;
};

typedef void (*sensor_trigger_handler_t)(const struct device *dev,
					 const struct sensor_trigger *trigger);

bool device_is_ready(const struct device *dev);
int device_init(const struct device *dev);
int sensor_trigger_set(const struct device *dev, const struct sensor_trigger *trigger,
		       sensor_trigger_handler_t handler);
int sensor_attr_set(const struct device *dev, enum sensor_channel chan, enum sensor_attribute attr,
		    const struct sensor_value *value);
int sensor_sample_fetch_chan(const struct device *dev, enum sensor_channel chan);
int sensor_channel_get(const struct device *dev, enum sensor_channel chan,
		       struct sensor_value *value);

static inline int32_t sensor_ms2_to_mg(const struct sensor_value *value)
{
	return value->val1;
}

#endif
