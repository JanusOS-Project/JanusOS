// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulator's heart rate and step sensor, see sim_health.h: a small Zephyr sensor driver.
 * A fetch takes the values as they are now; the channels give the last fetch, as a real
 * sensor's driver gives its last sample.
 */
#include "janus/drivers/sim_health.h"

#include "janus/drivers/sensor/health.h"

#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/spinlock.h>

#include <errno.h>

#define HEALTH_NODE DT_INST(0, janus_sim_health)

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(janus_sim_health) <= 1, "one health sensor only");

struct health_values {
	uint16_t bpm;
	uint8_t confidence;
	uint32_t steps;
};

static struct k_spinlock s_lock;
/* What the sensor reads now, and what the last fetch took */
static struct health_values s_now, s_sample;

void sim_health_set(uint16_t bpm, uint32_t steps, bool set_steps)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	s_now.bpm = bpm;
	if (set_steps)
		s_now.steps = steps;
	k_spin_unlock(&s_lock, key);
}

#if DT_NODE_HAS_STATUS_OKAY(HEALTH_NODE)

static int health_fetch(const struct device *dev, enum sensor_channel chan)
{
	k_spinlock_key_t key;

	ARG_UNUSED(dev);
	if (chan != SENSOR_CHAN_ALL)
		return -ENOTSUP;
	key = k_spin_lock(&s_lock);
	s_sample = s_now;
	k_spin_unlock(&s_lock, key);
	return 0;
}

static int health_get(const struct device *dev, enum sensor_channel chan, struct sensor_value *val)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	int rc = 0;

	ARG_UNUSED(dev);
	val->val2 = 0;
	switch ((int)chan) {
	case JANUS_SENSOR_CHAN_HR_BPM:
		val->val1 = s_sample.bpm;
		break;
	case JANUS_SENSOR_CHAN_HR_CONFIDENCE:
		val->val1 = s_sample.confidence;
		break;
	case JANUS_SENSOR_CHAN_STEPS:
		/* A sensor_value holds an int32_t: past it, the count stops */
		val->val1 = s_sample.steps > INT32_MAX ? INT32_MAX : (int32_t)s_sample.steps;
		break;
	default:
		rc = -ENOTSUP;
	}
	k_spin_unlock(&s_lock, key);
	return rc;
}

static DEVICE_API(sensor, health_api) = {
	.sample_fetch = health_fetch,
	.channel_get = health_get,
};

static int health_init(const struct device *dev)
{
	ARG_UNUSED(dev);
	s_now.bpm = DT_PROP(HEALTH_NODE, bpm);
	s_now.confidence = DT_PROP(HEALTH_NODE, confidence);
	s_now.steps = DT_PROP(HEALTH_NODE, steps);
	return 0;
}

SENSOR_DEVICE_DT_DEFINE(HEALTH_NODE, health_init, NULL, NULL, NULL, POST_KERNEL,
			CONFIG_SENSOR_INIT_PRIORITY, &health_api);

#endif /* janus,sim-health */
