// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Health tests: the health service on the ports' fake sensor (drivers/sensor/sim_health.c), driven
 * with sim_health_set() as the "health" debug command does, through Zephyr's sensor interface.
 *
 * Built with TEST_NO_HEALTH_SENSOR, the devicetree has the sensor but not its alias
 * health-sensor0 (no_health_sensor.overlay): a board without one, on which the service starts
 * and never publishes a heart rate or steps.
 *
 * What health publishes is watched on a work queue of the tests' own, set up before the
 * services start so that nothing published at boot is missed. A change of the sensor is only
 * seen at the next reading, so the groups wait a whole period after one.
 */
#include "harness.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/time.h"
#include "janus/drivers/sim_health.h"

#include <string.h>

#define POLL_MS	   (CONFIG_JANUS_HEALTH_POLL_S * 1000)
#define MEASURE_MS CONFIG_JANUS_HEALTH_MEASURE_MS

static dc_exec_t s_ex;

/* How many times health/hr and health/steps were published, and the first steps */
static int s_hr_pubs, s_steps_pubs;
static struct dc_health_steps s_first_steps;
/* Every health/hr_measure state, in order, as "<state> " */
static char s_measures[128];

static void on_hr(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)data;
	(void)user;
	s_hr_pubs++;
}

static void on_steps(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	if (s_steps_pubs++ == 0)
		memcpy(&s_first_steps, data, sizeof(s_first_steps));
}

static void on_measure(const struct dc_topic *t, const void *data, void *user)
{
	static const char *const states[] = {
		[DC_HR_IDLE] = "IDLE",
		[DC_HR_MEASURING] = "MEASURING",
		[DC_HR_DONE] = "DONE",
		[DC_HR_FAILED] = "FAILED",
	};
	uint8_t s = ((const struct dc_health_hr_measure *)data)->state;
	size_t n = strlen(s_measures);

	(void)t;
	(void)user;
	snprintf(s_measures + n, sizeof(s_measures) - n, "%s ",
		 s < DC_ARRAY_SIZE(states) ? states[s] : "?");
}

void test_health_watch(void)
{
	osal_workq_t q = osal_workq_create("hwatch", STACK_SIZE, RUNNER_PRIO + 1);

	s_ex = q != NULL ? dc_exec_create_workq(q) : NULL;
	if (s_ex == NULL || dc_subscribe(&dc_health_hr, s_ex, on_hr, NULL) == NULL ||
	    dc_subscribe(&dc_health_steps, s_ex, on_steps, NULL) == NULL ||
	    dc_subscribe(&dc_health_hr_measure, s_ex, on_measure, NULL) == NULL)
		printf("cannot watch health\n");
}

/* The measurement states since the last call, and forget them */
static const char *measures(void)
{
	static char seen[sizeof(s_measures)];

	/* Let the watch queue, below the runner, take what was published */
	osal_sleep_ms(10);
	memcpy(seen, s_measures, sizeof(seen));
	s_measures[0] = '\0';
	return seen;
}

struct reply {
	osal_sem_t sem;
	int status;
};

static void on_reply(int status, const void *result, void *user)
{
	struct reply *r = user;

	(void)result;
	r->status = status;
	osal_sem_post(r->sem);
}

/* health/hr_start; the status it got */
static int hr_start(void)
{
	struct reply r = { .sem = osal_sem_create(0, 1), .status = 1 };

	if (dc_call(&dc_health_hr_start, NULL, 0, s_ex, on_reply, &r, 1000, NULL) != DC_OK ||
	    osal_sem_wait(r.sem, 2000) != OSAL_OK)
		r.status = 1;
	osal_sem_delete(r.sem);
	return r.status;
}

#ifndef TEST_NO_HEALTH_SENSOR

static struct dc_health_hr hr_now(void)
{
	struct dc_health_hr hr = { 0 };

	CHECK_EQ(dc_read(&dc_health_hr, &hr, sizeof(hr)), DC_OK);
	return hr;
}

static struct dc_health_steps steps_now(void)
{
	struct dc_health_steps s = { 0 };

	CHECK_EQ(dc_read(&dc_health_steps, &s, sizeof(s)), DC_OK);
	return s;
}

static uint32_t clock_epoch(void)
{
	struct dc_time_clock c = { 0 };

	CHECK_EQ(dc_read(&dc_time_clock, &c, sizeof(c)), DC_OK);
	return c.epoch;
}

/*
 * What the sensor reads at boot is published once, and stays until the sensor changes. The steps go
 * back to 0 at midnight, which the groups before this one have been through.
 */
void test_health_boot(void)
{
	const struct dc_health_steps *s = &s_first_steps;
	int steps_pubs = s_steps_pubs;
	struct dc_health_hr hr;

	osal_sleep_ms(POLL_MS);
	hr = hr_now();
	CHECK(hr.bpm == 72 && hr.confidence == 90);
	CHECK(s->steps == 8432 && s->goal == CONFIG_JANUS_HEALTH_STEP_GOAL && s->meters == 0 &&
	      s->kcal == 0);
	CHECK_EQ(s_hr_pubs, 1);
	CHECK_EQ(s_steps_pubs, steps_pubs);
	CHECK(strcmp(measures(), "IDLE ") == 0);
}

/* A reading is published when it changed, the heart rate and the steps each on its own */
void test_health_readings(void)
{
	int hr_pubs = s_hr_pubs, steps_pubs = s_steps_pubs;
	/* The sensor has counted 8432 so far */
	uint32_t steps = steps_now().steps + 9000 - 8432;
	struct dc_health_hr hr;

	sim_health_set(96, 9000, true);
	osal_sleep_ms(POLL_MS);
	hr = hr_now();
	CHECK(hr.bpm == 96 && hr.confidence == 90);
	CHECK_EQ(steps_now().steps, steps);
	CHECK_EQ(s_hr_pubs, hr_pubs + 1);
	CHECK_EQ(s_steps_pubs, steps_pubs + 1);

	/* Unchanged for three readings: nothing published */
	osal_sleep_ms(3 * POLL_MS);
	CHECK_EQ(s_hr_pubs, hr_pubs + 1);
	CHECK_EQ(s_steps_pubs, steps_pubs + 1);

	/* Only the heart rate changes */
	sim_health_set(97, 0, false);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(hr_now().bpm, 97);
	CHECK_EQ(steps_now().steps, steps);
	CHECK_EQ(s_hr_pubs, hr_pubs + 2);
	CHECK_EQ(s_steps_pubs, steps_pubs + 1);

	/* A value set by hand goes at the next reading */
	hr.bpm = 40;
	CHECK_EQ(dc_publish(&dc_health_hr, &hr, sizeof(hr)), DC_OK);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(hr_now().bpm, 97);
}

/*
 * health/hr.at is the epoch of the latest time/clock. A clock published by the test stands for
 * the next minute: the time service's next one puts the real clock back.
 */
void test_health_at(void)
{
	struct dc_time_clock c;

	CHECK_EQ(dc_read(&dc_time_clock, &c, sizeof(c)), DC_OK);
	sim_health_set(80, 0, false);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(hr_now().at, clock_epoch());

	c.epoch += 12345;
	CHECK_EQ(dc_publish(&dc_time_clock, &c, sizeof(c)), DC_OK);
	sim_health_set(81, 0, false);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(hr_now().at, c.epoch);
}

/* One measurement: MEASURING at once, the reading and DONE after MEASURE_MS */
void test_health_measure(void)
{
	int hr_pubs;

	sim_health_set(64, 0, false);
	measures();
	CHECK_EQ(hr_start(), DC_OK);
	CHECK(strcmp(measures(), "MEASURING ") == 0);
	/* Asked again halfway: the same measurement, not one started over */
	osal_sleep_ms(MEASURE_MS / 2);
	CHECK_EQ(hr_start(), DC_OK);
	osal_sleep_ms(MEASURE_MS / 2 - 100);
	CHECK(strcmp(measures(), "") == 0);
	osal_sleep_ms(100);
	CHECK(strcmp(measures(), "DONE ") == 0);
	CHECK_EQ(hr_now().bpm, 64);
	CHECK_EQ(hr_now().at, clock_epoch());

	/* The result is published even when it is what health/hr holds */
	hr_pubs = s_hr_pubs;
	CHECK_EQ(hr_start(), DC_OK);
	osal_sleep_ms(MEASURE_MS + 10);
	CHECK(strcmp(measures(), "MEASURING DONE ") == 0);
	CHECK_EQ(s_hr_pubs, hr_pubs + 1);

	/* No heart rate, as off the wrist: FAILED, and health/hr keeps what it had */
	sim_health_set(0, 0, false);
	CHECK_EQ(hr_start(), DC_OK);
	osal_sleep_ms(MEASURE_MS + 10);
	CHECK(strcmp(measures(), "MEASURING FAILED ") == 0);
	CHECK_EQ(hr_now().bpm, 64);
	sim_health_set(72, 0, false);
	osal_sleep_ms(POLL_MS);
}

#else /* TEST_NO_HEALTH_SENSOR */

/* No sensor: the service is there, but has nothing to publish, and a measurement fails */
void test_health_no_sensor(void)
{
	struct dc_health_hr hr;
	struct dc_health_steps s;

	osal_sleep_ms(3 * POLL_MS);
	CHECK_EQ(dc_read(&dc_health_hr, &hr, sizeof(hr)), DC_ENODATA);
	CHECK_EQ(dc_read(&dc_health_steps, &s, sizeof(s)), DC_ENODATA);
	CHECK_EQ(s_hr_pubs, 0);
	CHECK_EQ(s_steps_pubs, 0);
	CHECK(strcmp(measures(), "IDLE ") == 0);

	CHECK_EQ(hr_start(), DC_OK);
	osal_sleep_ms(MEASURE_MS + 10);
	CHECK(strcmp(measures(), "MEASURING FAILED ") == 0);
	CHECK_EQ(dc_read(&dc_health_hr, &hr, sizeof(hr)), DC_ENODATA);
}

#endif /* TEST_NO_HEALTH_SENSOR */
