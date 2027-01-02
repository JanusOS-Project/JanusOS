// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The health service's backend, see health_hw.h: Zephyr's sensor interface on the
 * devicetree's alias health-sensor0, read on the private channel of janus/drivers/sensor/health.h.
 * Any driver that answers it does, as the simulator's fake (janus,sim-health). A board without the
 * alias has no such sensor.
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
		LOG_INF("no sensor that counts steps (alias health-sensor0)");
		return -1;
	}
	if (!device_is_ready(s_sensor)) {
		LOG_ERR("sensor %s not ready", s_sensor->name);
		s_sensor = NULL;
		return -1;
	}
	return 0;
}

int health_hw_read(uint32_t *steps)
{
	struct sensor_value v;

	if (s_sensor == NULL || sensor_sample_fetch(s_sensor) != 0 ||
	    sensor_channel_get(s_sensor, (enum sensor_channel)JANUS_SENSOR_CHAN_STEPS, &v) != 0)
		return -1;
	*steps = v.val1 < 0 ? 0 : (uint32_t)v.val1;
	return 0;
}
