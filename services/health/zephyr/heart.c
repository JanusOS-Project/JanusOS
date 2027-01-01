// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate's backend, see heart_hw.h: Zephyr's sensor interface on the devicetree's alias
 * heart0 (docs/architecture/heart-rate.md, "The sensor"), and the accelerometer's batches
 * (motion.c) brought onto its seconds by align.h.
 *
 * The sensor tells of a second on the system work queue, which only copies it. What the sink does
 * with it takes long, so a thread of our own calls it, and waits for the movement as well.
 */
#include "health/heart_hw.h"

#include <errno.h>

#ifdef CONFIG_JANUS_HEART
#include "health/align.h"
#include "health/zephyr/heart.h"

#include "janus/drivers/sensor/health.h"
#include "osal/zephyr.h"

#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <string.h>

LOG_MODULE_REGISTER(heart);

BUILD_ASSERT(JANUS_SENSOR_NO_READING == PULSE_MISSING, "the sensor's readings go to the pulse");

/* As many as may wait for their movement at once, and one that comes meanwhile */
#define LIGHTS (ALIGN_WAIT_MS / 1000 + 2)
/* A sensor that is on gives a second each second. One that is silent for so long was suspended
 * with the system, or hangs, and nobody else would say so */
#define SILENT_MS 5000

struct light {
	uint16_t light[PULSE_HZ];
	uint16_t dark, lamp;
	/* Of its first reading, and when it came */
	uint32_t at_ms, came_ms;
	bool skin;
};

static const struct device *const s_sensor = DEVICE_DT_GET(DT_ALIAS(heart0));
static const struct sensor_trigger s_second = {
	.type = SENSOR_TRIG_FIFO_WATERMARK,
	.chan = SENSOR_CHAN_GREEN,
};

static K_THREAD_STACK_DEFINE(s_stack, CONFIG_JANUS_HEART_STACK_SIZE);
static struct k_thread s_thread;
static K_SEM_DEFINE(s_wake, 0, 1);

/* Held by whoever starts and stops, and while the sink runs. Taken before s_data */
static K_MUTEX_DEFINE(s_turn);
static heart_sink_t s_sink;
static void *s_user;
/* What the sink is called with */
static struct heart_second s_out;
static struct heart_extra s_extra;

/* Held for a copy: the accelerometer's collector and the system work queue wait for it */
static K_MUTEX_DEFINE(s_data);
static bool s_on;
/* Which start it is: what was fetched before the last one is not of this one */
static unsigned s_start;
static struct align s_align;
static struct light s_lights[LIGHTS];
static unsigned s_first, s_count;
/* When the sensor was last heard of, and what it ended with */
static uint32_t s_heard;
static int s_error;
/* Since the start: seconds, samples without a movement, seconds nobody took in time */
static unsigned s_seconds, s_held, s_lost;

/* Without an accelerometer there is none to ask */
static void stay(bool on)
{
#ifdef CONFIG_JANUS_MOTION
	motion_hw_stay(on);
#else
	ARG_UNUSED(on);
#endif
}

static int channel(int chan, struct sensor_value *v)
{
	return sensor_channel_get(s_sensor, (enum sensor_channel)chan, v);
}

/* The second that the sensor has: -EAGAIN for none, or what it ended with */
static int take(struct light *l)
{
	struct sensor_value v;
	int rc = sensor_sample_fetch(s_sensor);

	for (unsigned i = 0; !rc && i < PULSE_HZ; i++) {
		rc = channel(SENSOR_CHAN_GREEN, &v);
		l->light[i] = v.val1;
	}
	if (!rc)
		rc = channel(SENSOR_CHAN_AMBIENT_LIGHT, &v);
	l->dark = v.val1;
	if (!rc)
		rc = channel(JANUS_SENSOR_CHAN_SECOND_LAMP, &v);
	l->lamp = v.val1;
	if (!rc)
		rc = channel(SENSOR_CHAN_PROX, &v);
	l->skin = v.val1 != 0;
	if (!rc)
		rc = channel(JANUS_SENSOR_CHAN_UPTIME, &v);
	l->at_ms = (uint32_t)v.val1 * MSEC_PER_SEC + v.val2 / USEC_PER_MSEC;
	return rc;
}

/* On the system work queue */
static void second(const struct device *dev, const struct sensor_trigger *trigger)
{
	struct light l = { 0 };
	unsigned start;
	int rc;

	ARG_UNUSED(dev);
	ARG_UNUSED(trigger);
	k_mutex_lock(&s_data, K_FOREVER);
	start = s_start;
	k_mutex_unlock(&s_data);
	rc = take(&l);
	if (rc == -EAGAIN)
		return;
	l.came_ms = k_uptime_get_32();
	k_mutex_lock(&s_data, K_FOREVER);
	if (s_on && start == s_start) {
		s_heard = l.came_ms;
		if (rc) {
			s_error = rc;
		} else {
			/* The thread does not get to run: the oldest one goes */
			if (s_count == LIGHTS) {
				s_first = (s_first + 1) % LIGHTS;
				s_count--;
				s_lost++;
			}
			s_lights[(s_first + s_count++) % LIGHTS] = l;
		}
	}
	k_mutex_unlock(&s_data);
	k_sem_give(&s_wake);
}

void heart_motion(const struct motion_sample *samples, unsigned count, uint32_t first)
{
	bool complete = false;

	k_mutex_lock(&s_data, K_FOREVER);
	if (s_on) {
		align_motion(&s_align, samples, count, first);
		complete = s_count != 0 && !align_waits(&s_align, s_lights[s_first].at_ms, 0);
	}
	k_mutex_unlock(&s_data);
	if (complete)
		k_sem_give(&s_wake);
}

const struct heart_extra *heart_extra(void)
{
	return &s_extra;
}

/* The next second into s_out, with s_data held */
static void fill(void)
{
	const struct light *l = &s_lights[s_first];

	s_out.at_ms = l->at_ms;
	s_out.skin = l->skin;
	memcpy(s_out.pulse.light, l->light, sizeof(l->light));
	s_extra = (struct heart_extra){
		.dark = l->dark,
		.lamp = l->lamp,
		.held = align_second(&s_align, l->at_ms, s_out.pulse.motion),
	};
	s_first = (s_first + 1) % LIGHTS;
	s_count--;
	s_seconds++;
	s_held += s_extra.held;
}

/* With s_turn held */
static void off(void)
{
	const struct sensor_value none = { 0 };

	/* What the chip did not hear the driver tells it again */
	(void)sensor_attr_set(s_sensor, SENSOR_CHAN_GREEN, SENSOR_ATTR_SAMPLING_FREQUENCY, &none);
	k_mutex_lock(&s_data, K_FOREVER);
	s_on = false;
	s_count = 0;
	s_error = 0;
	k_mutex_unlock(&s_data);
	stay(false);
	s_sink = NULL;
	/* Some are missing at the start, until the accelerometer is awake */
	if (s_held > PULSE_MOTION_HZ || s_lost != 0)
		LOG_WRN("of %u s: %u samples without movement, %u s lost", s_seconds, s_held,
			s_lost);
}

/* What there is to do, with s_turn held. Returns how long there is nothing else */
static k_timeout_t serve(void)
{
	uint32_t now, waited = 0, limit = SILENT_MS;
	bool ready = false;
	int error;

	k_mutex_lock(&s_data, K_FOREVER);
	now = k_uptime_get_32();
	error = s_error;
	if (!s_on) {
		k_mutex_unlock(&s_data);
		return K_FOREVER;
	}
	if (!error && s_count != 0) {
		waited = now - s_lights[s_first].came_ms;
		limit = ALIGN_WAIT_MS;
		ready = !align_waits(&s_align, s_lights[s_first].at_ms, waited);
		if (ready)
			fill();
	} else if (!error) {
		waited = now - s_heard;
		if (waited >= SILENT_MS)
			error = -ETIMEDOUT;
	}
	k_mutex_unlock(&s_data);
	if (error) {
		heart_sink_t sink = s_sink;
		void *user = s_user;

		LOG_WRN("the sensor ended (%d)", error);
		off();
		sink(NULL, error, user);
		return K_NO_WAIT;
	}
	if (ready) {
		s_sink(&s_out, 0, s_user);
		return K_NO_WAIT;
	}
	return K_MSEC(limit - waited);
}

static void run(void *a, void *b, void *c)
{
	k_timeout_t wait = K_FOREVER;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		(void)k_sem_take(&s_wake, wait);
		k_mutex_lock(&s_turn, K_FOREVER);
		wait = serve();
		k_mutex_unlock(&s_turn);
	}
}

static bool find(void)
{
	int rc;

	if (!device_is_ready(s_sensor))
		(void)device_init(s_sensor);
	/* The driver says why not */
	if (!device_is_ready(s_sensor))
		return false;
	rc = sensor_trigger_set(s_sensor, &s_second, second);
	if (rc) {
		LOG_ERR("the sensor tells of nothing (%d)", rc);
		return false;
	}
	k_thread_create(&s_thread, s_stack, K_THREAD_STACK_SIZEOF(s_stack), run, NULL, NULL, NULL,
			osal_zephyr_prio(CONFIG_JANUS_HEART_PRIO), 0, K_NO_WAIT);
	k_thread_name_set(&s_thread, "heart");
	return true;
}

bool heart_hw_present(void)
{
	static enum {
		UNKNOWN,
		ABSENT,
		PRESENT
	} s_found;

	k_mutex_lock(&s_turn, K_FOREVER);
	if (s_found == UNKNOWN)
		s_found = find() ? PRESENT : ABSENT;
	k_mutex_unlock(&s_turn);
	return s_found == PRESENT;
}

int heart_hw_start(heart_sink_t sink, void *user)
{
	const struct sensor_value rate = { .val1 = PULSE_HZ };
	int rc;

	if (!heart_hw_present())
		return -ENODEV;
	k_mutex_lock(&s_turn, K_FOREVER);
	if (s_sink != NULL) {
		k_mutex_unlock(&s_turn);
		return -EBUSY;
	}
	s_sink = sink;
	s_user = user;
	k_mutex_lock(&s_data, K_FOREVER);
	align_begin(&s_align);
	s_start++;
	s_first = s_count = 0;
	s_error = 0;
	s_heard = k_uptime_get_32();
	s_seconds = s_held = s_lost = 0;
	s_on = true;
	k_mutex_unlock(&s_data);
	stay(true);
	rc = sensor_attr_set(s_sensor, SENSOR_CHAN_GREEN, SENSOR_ATTR_SAMPLING_FREQUENCY, &rate);
	if (rc)
		off();
	k_mutex_unlock(&s_turn);
	/* To look after a sensor that stays silent */
	k_sem_give(&s_wake);
	return rc;
}

void heart_hw_stop(void)
{
	k_mutex_lock(&s_turn, K_FOREVER);
	if (s_sink != NULL)
		off();
	k_mutex_unlock(&s_turn);
}
#else
/* A board without the sensor */
bool heart_hw_present(void)
{
	return false;
}

int heart_hw_start(heart_sink_t sink, void *user)
{
	(void)sink;
	(void)user;
	return -ENODEV;
}

void heart_hw_stop(void)
{
}
#endif
