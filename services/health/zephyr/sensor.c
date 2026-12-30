// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The health service's backend, see health_hw.h: Zephyr's sensor interface on the
 * devicetree's alias health-sensor0, read on the private channels of janus/drivers/sensor/health.h.
 * Any driver that answers them does: the simulator's fake (janus,sim-health), the watch's
 * heart rate chip later. A board without the alias has no sensor, and the service no readings.
 */
#include "health/health_hw.h"

#include "janus/drivers/sensor/health.h"
#include "osal/log.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/sensor.h>

LOG_MODULE_DECLARE(svc_health, CONFIG_JANUS_SVC_HEALTH_LOG_LEVEL);

#if DT_HAS_ALIAS(health_sensor0)
static const struct device *s_sensor = DEVICE_DT_GET(DT_ALIAS(health_sensor0));
#else
static const struct device *s_sensor;
#endif

int health_hw_init(void)
{
	if (s_sensor == NULL) {
		LOG_INF("no sensor (alias health-sensor0), no combined health sensor");
		return -1;
	}
	if (!device_is_ready(s_sensor)) {
		LOG_ERR("sensor %s not ready", s_sensor->name);
		s_sensor = NULL;
		return -1;
	}
	return 0;
}

/* One channel's value, val1 clamped to [0, max] */
static int channel(enum janus_sensor_channel chan, uint32_t max, uint32_t *out)
{
	struct sensor_value v;

	if (sensor_channel_get(s_sensor, (enum sensor_channel)chan, &v) != 0)
		return -1;
	*out = v.val1 < 0 ? 0 : (uint32_t)v.val1 > max ? max : (uint32_t)v.val1;
	return 0;
}

int health_hw_read(struct health_sample *s)
{
	uint32_t bpm, confidence, steps;

	if (s_sensor == NULL || sensor_sample_fetch(s_sensor) != 0)
		return -1;
	if (channel(JANUS_SENSOR_CHAN_HR_BPM, UINT16_MAX, &bpm) != 0 ||
	    channel(JANUS_SENSOR_CHAN_HR_CONFIDENCE, 100, &confidence) != 0 ||
	    channel(JANUS_SENSOR_CHAN_STEPS, UINT32_MAX, &steps) != 0)
		return -1;
	s->bpm = (uint16_t)bpm;
	s->confidence = (uint8_t)confidence;
	s->steps = steps;
	return 0;
}
