// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Health tests: the health service on the ports' fake step sensor (drivers/sensor/sim_health.c),
 * driven with sim_health_set() as the "health" debug command does, through Zephyr's sensor
 * interface. And what there is of a heart rate on a watch without a sensor for it, which these
 * boards are: nothing.
 *
 * Built with TEST_NO_HEALTH_SENSOR, the devicetree has the step sensor but not its alias
 * health-sensor0 (no_health_sensor.overlay): a board without one, on which the service starts
 * and never publishes steps.
 *
 * What health publishes is watched on a work queue of the tests' own, set up before the
 * services start so that nothing published at boot is missed. A change of the sensor is only
 * seen at the next reading, so the groups wait a whole period after one.
 */
#include "harness.h"

#include "datacenter/topics/health.h"
#include "janus/drivers/sim_health.h"

#include <string.h>

#define POLL_MS (CONFIG_JANUS_HEALTH_POLL_S * 1000)

static dc_exec_t s_ex;

/* How many times the heart rate's states and health/steps were published, and the first steps */
static int s_heart_pubs, s_steps_pubs;
static struct dc_health_steps s_first_steps;

static void on_heart(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)data;
	(void)user;
	s_heart_pubs++;
}

static void on_steps(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	if (s_steps_pubs++ == 0)
		memcpy(&s_first_steps, data, sizeof(s_first_steps));
}

void test_health_watch(void)
{
	osal_workq_t q = osal_workq_create("hwatch", STACK_SIZE, RUNNER_PRIO + 1);

	s_ex = q != NULL ? dc_exec_create_workq(q) : NULL;
	if (s_ex == NULL || dc_subscribe(&dc_health_hr, s_ex, on_heart, NULL) == NULL ||
	    dc_subscribe(&dc_health_hr_measure, s_ex, on_heart, NULL) == NULL ||
	    dc_subscribe(&dc_health_hr_day, s_ex, on_heart, NULL) == NULL ||
	    dc_subscribe(&dc_health_steps, s_ex, on_steps, NULL) == NULL)
		printf("cannot watch health\n");
}

static void on_reply(int status, const void *result, void *user)
{
	(void)status;
	(void)result;
	(void)user;
}

/* No heart rate sensor: no state has a value, there is no history, and nobody takes the command */
void test_health_no_heart(void)
{
	const struct dc_health_hr_live live = { .on = 1 };
	struct dc_health_hr_measure measure;
	struct dc_health_hr_day day;
	struct dc_health_hr hr;
	struct {
		struct dc_health_history head;
		struct dc_health_hr_bucket bucket;
	} history;
	uint32_t from = 0;

	CHECK_EQ(dc_read(&dc_health_hr, &hr, sizeof(hr)), DC_ENODATA);
	CHECK_EQ(dc_read(&dc_health_hr_measure, &measure, sizeof(measure)), DC_ENODATA);
	CHECK_EQ(dc_read(&dc_health_hr_day, &day, sizeof(day)), DC_ENODATA);
	CHECK_EQ(dc_query(&dc_health_hr_history, &from, sizeof(from), &history, sizeof(history),
			  NULL),
		 DC_ENODATA);
	CHECK_EQ(dc_call(&dc_health_hr_live, &live, sizeof(live), s_ex, on_reply, NULL, 1000, NULL),
		 DC_ENOENT);
	CHECK_EQ(s_heart_pubs, 0);
}

#ifndef TEST_NO_HEALTH_SENSOR

static struct dc_health_steps steps_now(void)
{
	struct dc_health_steps s = { 0 };

	CHECK_EQ(dc_read(&dc_health_steps, &s, sizeof(s)), DC_OK);
	return s;
}

/*
 * What the sensor reads at boot is published once, and stays until the sensor changes. The steps go
 * back to 0 at midnight, which the groups before this one have been through.
 */
void test_health_boot(void)
{
	const struct dc_health_steps *s = &s_first_steps;
	int steps_pubs = s_steps_pubs;

	osal_sleep_ms(POLL_MS);
	CHECK(s->steps == 8432 && s->goal == CONFIG_JANUS_HEALTH_STEP_GOAL && s->meters == 0 &&
	      s->kcal == 0);
	CHECK_EQ(s_steps_pubs, steps_pubs);
}

/* A reading is published when it changed, and not otherwise */
void test_health_readings(void)
{
	int steps_pubs = s_steps_pubs;
	/* The sensor has counted 8432 so far */
	uint32_t steps = steps_now().steps + 9000 - 8432;

	sim_health_set(9000);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(steps_now().steps, steps);
	CHECK_EQ(s_steps_pubs, steps_pubs + 1);

	/* Unchanged for three readings: nothing published */
	osal_sleep_ms(3 * POLL_MS);
	CHECK_EQ(s_steps_pubs, steps_pubs + 1);
}

#else /* TEST_NO_HEALTH_SENSOR */

/* No sensor: the service is there, but has nothing to publish */
void test_health_no_sensor(void)
{
	struct dc_health_steps s;

	osal_sleep_ms(3 * POLL_MS);
	CHECK_EQ(dc_read(&dc_health_steps, &s, sizeof(s)), DC_ENODATA);
	CHECK_EQ(s_steps_pubs, 0);
}

#endif /* TEST_NO_HEALTH_SENSOR */
