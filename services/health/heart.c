// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate on the watch: what the rules in measure.c are told, and what follows from them.
 * docs/architecture/heart-rate.md, "When it measures" and "Who does what".
 *
 * Three threads meet here, and s_lock guards what they share, for a few microseconds at a time:
 *
 * - the system work queue, which hears of everything that gives a reason for the light or takes it
 *   away, once a minute and as it happens. It never waits for the sensor.
 * - the sensor's own thread, which brings a second of readings at a time and works out the pulse,
 *   outside the lock.
 * - a work queue of our own, below the GUI, for nothing but turning the light on and off: both talk
 *   to the chip, and off also waits for the sensor's thread.
 *
 * No reading goes into the log, whatever its level.
 */
#ifdef CONFIG_JANUS_HEART
#include "health/heart.h"

#include "core/svc.h"
#include "health/activity.h"
#include "health/heart_hw.h"
#include "health/measure.h"
#include "health/pulse.h"
#include "health/sitting.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "osal/log.h"
#include "osal/osal.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

LOG_MODULE_DECLARE(svc_health, CONFIG_JANUS_SVC_HEALTH_LOG_LEVEL);

/* For the sensor's driver and its bus; below the GUI, above the sensor's own thread */
#define SWITCH_STACK 2048
#define SWITCH_PRIO  18

static osal_mutex_t s_lock;
static struct measure s_rules;
/* The light is on, as far as the one who turns it has come */
static bool s_on;
/* health/hr_measure as published last */
static uint8_t s_state;
/* How the watch lay when it was found off the arm */
static struct motion_sample s_left;
static bool s_left_known;

/* Held while the light is turned on or off, and for the decision to do so */
static osal_mutex_t s_turning;
static osal_work_t s_switch;

/* The sensor's thread alone, and whoever turns the light on before that has anything to bring */
static bool s_feeding;
static uint32_t s_next_ms;

/* After the rules were told something, with s_lock held */
static void settle(void)
{
	const struct dc_health_hr_measure now = { .state = measure_state(&s_rules) };

	if (now.state != s_state) {
		s_state = now.state;
		dc_publish(&dc_health_hr_measure, &now, sizeof(now));
	}
	if (measure_light(&s_rules) != s_on)
		osal_work_submit(s_switch);
}

/* The light did not go on, or went off by itself */
static void failed(int err)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	/* Not if it is being turned off anyway: nobody misses it then */
	if (s_on) {
		s_on = false;
		measure_failed(&s_rules);
		/* A development recording has it (pulse_record.h), which is no fault */
		if (err != -EBUSY)
			LOG_WRN("the heart rate sensor does not measure (%d)", err);
	}
	settle();
	osal_mutex_unlock(s_lock);
}

/* On the sensor's thread, once a second */
static void on_second(const struct heart_second *s, int err, void *user)
{
	struct pulse_rate rate = { 0 };
	unsigned todo;

	(void)user;
	if (s == NULL) {
		failed(err);
		return;
	}
	if (!s->skin) {
		s_feeding = false;
	} else {
		/* After a gap, or off the arm, it is another stretch of the pulse */
		if (!s_feeding || s->at_ms != s_next_ms)
			pulse_begin();
		s_feeding = true;
		s_next_ms = s->at_ms + 1000;
		rate = pulse_feed(&s->pulse);
	}
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	todo = measure_second(&s_rules, osal_time_ms(), s->skin, rate.bpm, rate.confidence);
	if (todo & MEASURE_LEFT)
		s_left_known = sitting_pose(&s_left);
	if (todo & MEASURE_TELL)
		activity_heart(rate.bpm, rate.confidence);
	if (todo & MEASURE_COUNT)
		activity_heart_count(rate.bpm, !rate.moving);
	settle();
	osal_mutex_unlock(s_lock);
}

/* Until the light is as the rules want it, which may change meanwhile */
static void on_switch(void *arg)
{
	bool done = false;

	(void)arg;
	while (!done) {
		bool light;
		int rc;

		osal_mutex_lock(s_turning, OSAL_WAIT_FOREVER);
		osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
		light = measure_light(&s_rules);
		done = light == s_on;
		s_on = light;
		osal_mutex_unlock(s_lock);
		if (!done && light) {
			s_feeding = false;
			rc = heart_hw_start(on_second, NULL);
			if (rc != 0)
				failed(rc);
		} else if (!done) {
			heart_hw_stop();
		}
		osal_mutex_unlock(s_turning);
	}
}

static void tell(enum measure_fact fact, bool so)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	measure_tell(&s_rules, fact, so);
	settle();
	osal_mutex_unlock(s_lock);
}

static void on_setting(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	tell(MEASURE_ON, ((const struct dc_settings_heart *)data)->on != 0);
}

static void on_screen(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	tell(MEASURE_LIT, ((const struct dc_system_screen *)data)->state == DC_SCREEN_ON);
}

static void on_battery(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	tell(MEASURE_CHARGING, sitting_on_charger(data));
}

static void on_saver(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	tell(MEASURE_SAVING, ((const struct dc_power_saver *)data)->on != 0);
}

static void on_clock(const struct dc_topic *t, const void *data, void *user)
{
	struct measure_minute minute = {
		.clock_set = activity_clock_set(),
		.moving = sitting_moves(),
	};
	struct motion_sample pose;
	bool known = sitting_pose(&pose);

	(void)t;
	(void)data;
	(void)user;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	minute.posed = known && s_left_known;
	minute.as_left = minute.posed && sitting_same(&pose, &s_left);
	measure_minute(&s_rules, osal_time_ms(), &minute);
	settle();
	osal_mutex_unlock(s_lock);
}

static void on_live(dc_call_t call, const void *args, void *user)
{
	(void)user;
	tell(MEASURE_PAGE, ((const struct dc_health_hr_live *)args)->on != 0);
	dc_reply(call, DC_OK, NULL);
}

void heart_stopping(void)
{
	/* A watch without the sensor */
	if (s_lock == NULL)
		return;
	tell(MEASURE_STOPPED, true);
	/* Whoever is turning it on has done so then, and nobody begins to */
	osal_mutex_lock(s_turning, OSAL_WAIT_FOREVER);
	heart_hw_stop();
	osal_mutex_unlock(s_turning);
}

void heart_start(void)
{
	const struct dc_health_hr_measure idle = { .state = DC_HR_IDLE };
	osal_workq_t q;

	if (!heart_hw_present())
		return;
	s_turning = osal_mutex_create();
	q = osal_workq_create("heart switch", SWITCH_STACK, SWITCH_PRIO);
	s_switch = q != NULL ? osal_work_create(q, on_switch, NULL) : NULL;
	s_lock = s_turning != NULL && s_switch != NULL ? osal_mutex_create() : NULL;
	if (s_lock == NULL) {
		LOG_ERR("out of memory: no heart rate");
		return;
	}
	s_state = idle.state;
	measure_begin(&s_rules, osal_time_ms(), CONFIG_JANUS_HEALTH_HEART_PERIOD_MIN * 60000u);
	/* hr_measure last: with it everybody knows that there is a heart rate */
	if (dc_command_handle(&dc_health_hr_live, svc_system_ex(), on_live, NULL) != DC_OK ||
	    dc_subscribe(&dc_settings_heart, svc_system_ex(), on_setting, NULL) == NULL ||
	    dc_subscribe(&dc_system_screen, svc_system_ex(), on_screen, NULL) == NULL ||
	    dc_subscribe(&dc_power_battery, svc_system_ex(), on_battery, NULL) == NULL ||
	    dc_subscribe(&dc_power_saver, svc_system_ex(), on_saver, NULL) == NULL ||
	    dc_subscribe(&dc_time_clock, svc_system_ex(), on_clock, NULL) == NULL ||
	    dc_publish(&dc_health_hr_measure, &idle, sizeof(idle)) != DC_OK)
		LOG_ERR("cannot measure the heart rate");
}
#endif /* CONFIG_JANUS_HEART */
