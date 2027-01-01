// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Steps come from the wrist's movement (motion.c) or, where there is no stream of that, as on the
 * simulator, from a sensor that counts them itself and is read here on the system queue. Either
 * way they go to activity.c, which publishes health/steps, and to sitting.c, which reminds the
 * wearer to get up. The heart rate is heart.c's.
 */
#include "core/svc.h"
#include "health/activity.h"
#include "health/health_hw.h"
#ifdef CONFIG_JANUS_HEART
#include "health/heart.h"
#endif
#include "health/motion.h"
#include "health/sitting.h"
#ifdef CONFIG_JANUS_MOTION_OUTCOME
#include "health/outcome.h"
#endif
#ifdef CONFIG_JANUS_PULSE_RECORD
#include "health/pulse_record.h"
#endif
#ifdef CONFIG_JANUS_MOTION_REPLAY
#include "health/replay.h"
#endif

#include "osal/osal.h"
#include "osal/log.h"

#include <stdint.h>

LOG_MODULE_DECLARE(svc_health, CONFIG_JANUS_SVC_HEALTH_LOG_LEVEL);

#ifndef CONFIG_JANUS_MOTION
static osal_work_t s_poll;

static void on_poll(void *arg)
{
	uint32_t steps;

	(void)arg;
	osal_work_schedule(s_poll, CONFIG_JANUS_HEALTH_POLL_S * 1000);
	if (health_hw_read(&steps) != 0) {
		LOG_ERR("cannot read the sensor");
		return;
	}
	activity_counter(steps);
	sitting_counter(steps);
}
#endif

int health_start(void)
{
	if (activity_start() != 0 || sitting_start() != 0)
		return -1;
#ifdef CONFIG_JANUS_HEART
	heart_start();
#endif
#ifdef CONFIG_JANUS_MOTION_REPLAY
	replay_start();
#endif
#ifdef CONFIG_JANUS_PULSE_RECORD
	pulse_record_start();
#endif
#if defined(CONFIG_JANUS_MOTION_OUTCOME)
	if (outcome_start() != 0 || motion_hw_start(outcome_consume))
		LOG_WRN("accelerometer unavailable");
#elif defined(CONFIG_JANUS_MOTION)
	if (motion_hw_start(motion_consume))
		LOG_WRN("accelerometer unavailable");
#endif
#ifndef CONFIG_JANUS_MOTION
	/* Without a sensor the service still starts: there is just nothing to read */
	if (health_hw_init() == 0) {
		s_poll = osal_work_create(svc_system_q(), on_poll, NULL);
		if (s_poll == NULL) {
			LOG_INF("out of memory");
			return -1;
		}
		osal_work_submit(s_poll);
	}
#endif
	return 0;
}
