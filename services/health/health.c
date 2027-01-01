// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The combined sensor provides heart rate and, on simulator boards, steps. With a dedicated motion
 * stream that one alone counts them. Either way they go to activity.c, which publishes
 * health/steps, and to sitting.c, which reminds the wearer to get up. Heart rate reads and
 * measurements remain on the system queue.
 *
 * health/hr_start measures once: health/hr_measure says MEASURING, and
 * CONFIG_JANUS_HEALTH_MEASURE_MS later the sensor is read; health/hr is published with what it
 * read, changed or not, and hr_measure says DONE, or FAILED when the sensor could not be read
 * or had no heart rate. Until the first measurement hr_measure says IDLE.
 */
#include "core/svc.h"
#include "health/activity.h"
#include "health/health_hw.h"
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

#include "datacenter/datacenter.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/time.h"
#include "osal/osal.h"
#include "osal/log.h"

#include <stdbool.h>
#include <stdint.h>

LOG_MODULE_DECLARE(svc_health, CONFIG_JANUS_SVC_HEALTH_LOG_LEVEL);

static osal_work_t s_poll;
static osal_work_t s_measure;
/* Whether a measurement is under way; on the system work queue */
static bool s_measuring;
/* The epoch of the latest time/clock, 0 before the first; on the system work queue */
static uint32_t s_epoch;

static void on_clock(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	s_epoch = ((const struct dc_time_clock *)data)->epoch;
}

/* What one reading changes: health/hr when not the value it holds, and the count of steps */
static void publish(const struct health_sample *s)
{
	struct dc_health_hr hr = { .bpm = s->bpm, .confidence = s->confidence, .at = s_epoch };
	struct dc_health_hr hr_now;

	/* No heart rate, as off the wrist, is no news: health/hr keeps the last one and its time */
	if (s->bpm != 0 && (dc_read(&dc_health_hr, &hr_now, sizeof(hr_now)) != DC_OK ||
			    hr_now.bpm != hr.bpm || hr_now.confidence != hr.confidence))
		dc_publish(&dc_health_hr, &hr, sizeof(hr));
#ifndef CONFIG_JANUS_MOTION
	activity_counter(s->steps);
	sitting_counter(s->steps);
#endif
}

static void on_poll(void *arg)
{
	struct health_sample s;

	(void)arg;
	osal_work_schedule(s_poll, CONFIG_JANUS_HEALTH_POLL_S * 1000);
	if (health_hw_read(&s) == 0)
		publish(&s);
	else
		LOG_ERR("cannot read the sensor");
}

static void measure_state(enum dc_hr_measure_state state)
{
	struct dc_health_hr_measure m = { .state = state };

	dc_publish(&dc_health_hr_measure, &m, sizeof(m));
}

/* The end of a measurement: the reading, whatever health/hr holds, or FAILED */
static void on_measured(void *arg)
{
	struct health_sample s;
	struct dc_health_hr hr;

	(void)arg;
	s_measuring = false;
	if (health_hw_read(&s) != 0 || s.bpm == 0) {
		measure_state(DC_HR_FAILED);
		return;
	}
	hr = (struct dc_health_hr){ .bpm = s.bpm, .confidence = s.confidence, .at = s_epoch };
	dc_publish(&dc_health_hr, &hr, sizeof(hr));
	measure_state(DC_HR_DONE);
}

/*
 * health/hr_start: replies at once, the result comes in the states. One asked for during a
 * measurement is that measurement: it does not start over.
 */
static void on_hr_start(dc_call_t call, const void *args, void *user)
{
	(void)args;
	(void)user;
	if (!s_measuring) {
		s_measuring = true;
		measure_state(DC_HR_MEASURING);
		osal_work_schedule(s_measure, CONFIG_JANUS_HEALTH_MEASURE_MS);
	}
	dc_reply(call, DC_OK, NULL);
}

int health_start(void)
{
	s_poll = osal_work_create(svc_system_q(), on_poll, NULL);
	s_measure = osal_work_create(svc_system_q(), on_measured, NULL);
	if (s_poll == NULL || s_measure == NULL) {
		LOG_INF("out of memory");
		return -1;
	}
	if (dc_subscribe(&dc_time_clock, svc_system_ex(), on_clock, NULL) == NULL) {
		LOG_ERR("cannot subscribe to %s", dc_time_clock.name);
		return -1;
	}
	if (dc_command_handle(&dc_health_hr_start, svc_system_ex(), on_hr_start, NULL) != DC_OK) {
		LOG_ERR("cannot handle %s", dc_health_hr_start.name);
		return -1;
	}
	measure_state(DC_HR_IDLE);
	if (activity_start() != 0 || sitting_start() != 0)
		return -1;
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
	/* Without a sensor the service still starts: there is just nothing to read */
	if (health_hw_init() == 0)
		osal_work_submit(s_poll);
	return 0;
}
