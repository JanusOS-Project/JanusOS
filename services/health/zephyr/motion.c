// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Drain accelerometer batches outside the system and GUI queues.
 */
#ifdef CONFIG_JANUS_MOTION
#include "health/motion_hw.h"
#include "health/motion_idle.h"
#ifdef CONFIG_JANUS_HEART
#include "health/zephyr/heart.h"
#endif

#include "osal/zephyr.h"
#include "power/latency.h"
#ifdef CONFIG_JANUS_POWER_MONITOR
#include "trace/power.h"
#endif
#include <zephyr/pm/policy.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#ifdef CONFIG_JANUS_MOTION_CAPTURE
#include <zephyr/sys/base64.h>
#endif

LOG_MODULE_REGISTER(motion);

#ifdef CONFIG_JANUS_MOTION_REPLAY
/* Recorded samples have a time of their own, and may come faster than it goes by */
#include "janus/drivers/sensor/accel_replay.h"
#define SAMPLED_MS() accel_replay_now()
#else
#define SAMPLED_MS() k_uptime_get_32()
#endif

#define BATCH	   32
#define SHORT_MS   80U
#define LONG_MS	   200U
#define INITIAL_MS 2000U
#define FOLLOW_MS  400U
/* Above the service queue: drain a finite FIFO even during a synchronous service sample. */
#define COLLECT_PRIO osal_zephyr_prio(CONFIG_JANUS_SVC_SYSTEM_PRIO - 1)
/* Below the GUI, the storage and the boot thread, above the applications: see bring_up() */
#define BRING_UP_PRIO osal_zephyr_prio(25)

static const struct device *const accel = DEVICE_DT_GET(DT_ALIAS(accel0));
static const struct sensor_trigger watermark = {
	.type = SENSOR_TRIG_FIFO_WATERMARK,
	.chan = SENSOR_CHAN_ACCEL_XYZ,
};
static const struct sensor_value rate = { .val1 = 1000 / MOTION_SAMPLE_MS };
static K_SEM_DEFINE(ready, 0, 1);
static K_THREAD_STACK_DEFINE(stack, 3072);
static struct k_thread worker;
static motion_sink_t consume;
/* motion_hw_stay() */
static volatile bool staying;

static void available(const struct device *dev, const struct sensor_trigger *trigger)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(trigger);
	k_sem_give(&ready);
}

#ifdef CONFIG_JANUS_MOTION_IDLE
static const struct sensor_trigger movement = {
	.type = SENSOR_TRIG_MOTION,
	.chan = SENSOR_CHAN_ACCEL_XYZ,
};

static K_SEM_DEFINE(moved, 0, 1);

static void movement_detected(const struct device *dev, const struct sensor_trigger *trigger)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(trigger);
#ifdef CONFIG_JANUS_POWER_TRACE
	pmon_trigger(PMON_WRIST);
#endif
	k_sem_give(&moved);
}

static int wait_for_motion(void)
{
	int rc;

	k_sem_reset(&moved);
	rc = sensor_trigger_set(accel, &movement, movement_detected);
	if (rc)
		return rc;
#ifdef CONFIG_JANUS_MOTION_STATS
	LOG_INF("motion armed");
#endif
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_motion_armed(true);
#endif
	/* One that came since the trigger was set has given the semaphore */
	if (!staying)
		k_sem_take(&moved, K_FOREVER);
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_motion_armed(false);
#endif
	k_sem_reset(&ready);
	rc = sensor_trigger_set(accel, &watermark, available);
#ifdef CONFIG_JANUS_MOTION_STATS
	LOG_INF("motion resumed (%d)", rc);
#endif
	return rc;
}
#endif

static int drain(struct motion_sample *samples)
{
	for (int i = 0; i < BATCH; i++) {
		struct sensor_value xyz[3];
		int rc = sensor_sample_fetch_chan(accel, SENSOR_CHAN_ACCEL_XYZ);

		if (rc == -EAGAIN)
			return i;
		if (rc)
			return rc;
		rc = sensor_channel_get(accel, SENSOR_CHAN_ACCEL_XYZ, xyz);
		if (rc)
			return rc;
		samples[i].x = sensor_ms2_to_mg(&xyz[0]);
		samples[i].y = sensor_ms2_to_mg(&xyz[1]);
		samples[i].z = sensor_ms2_to_mg(&xyz[2]);
	}
	return BATCH;
}

#ifdef CONFIG_JANUS_MOTION_CAPTURE
static void capture(const struct motion_sample *samples, unsigned count, uint32_t first, bool gap)
{
	/* Keep lines short enough for the retained log. The board is little-endian. */
	for (unsigned i = 0; i < count; i += 8) {
		uint8_t encoded[65];
		size_t n;
		size_t size = MIN(count - i, 8U) * sizeof(*samples);

		if (!base64_encode(encoded, sizeof(encoded), &n, (const uint8_t *)&samples[i],
				   size))
			LOG_INF("xyz %u %u %s", first + i * MOTION_SAMPLE_MS, gap && !i,
				(char *)encoded);
	}
}
#endif

static int restart(void)
{
	int rc = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SAMPLING_FREQUENCY,
				 &rate);

	return rc ? rc : sensor_trigger_set(accel, &watermark, available);
}

static int start(void)
{
	int rc = sensor_trigger_set(accel, &watermark, available);

	if (rc)
		return rc;
	rc = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SAMPLING_FREQUENCY, &rate);
	if (rc)
		sensor_trigger_set(accel, &watermark, NULL);
	return rc;
}

/* Reach a sensor that was not there when the system started, or that the board leaves to us
 * (zephyr,deferred-init). A bus that hangs keeps the CPU for as long, up to 130 ms at each try, so
 * the tries are made below the GUI. Between them the driver has the supply off and nothing keeps
 * the watch awake. */
static bool bring_up(void)
{
	/* The tries after the first are about 1, 5 and 30 s after the start */
	static const uint8_t pauses_s[] = { 1, 4, 25 };

	for (unsigned i = 0;; i++) {
		int rc;

		k_thread_priority_set(k_current_get(), BRING_UP_PRIO);
		rc = device_init(accel);
		if (!rc || rc == -EALREADY) {
			k_thread_priority_set(k_current_get(), COLLECT_PRIO);
			rc = start();
			if (!rc)
				return true;
		}
		if (i == ARRAY_SIZE(pauses_s)) {
			LOG_WRN("accelerometer unavailable (%d)", rc);
			return false;
		}
		k_sleep(K_SECONDS(pauses_s[i]));
	}
}

static void collect(void *a, void *b, void *c)
{
	struct motion_sample samples[BATCH];
	struct pm_policy_latency_request sensor;
	enum motion_boundary boundary = MOTION_RESET;
	unsigned short_left = INITIAL_MS;
	unsigned batch_ms = SHORT_MS;
	bool fixed_batch = false;
	uint32_t next = 0;
	unsigned failures = 0;
	int recovery = 0;
#ifdef CONFIG_JANUS_MOTION_IDLE
	struct motion_idle idle = { 0 };
	bool park = false;
	unsigned retries = 0;
#endif
#ifdef CONFIG_JANUS_MOTION_STATS
	unsigned irq = 0, timeouts = 0, total = 0, errors = 0;
	uint32_t report = k_uptime_get_32();
#endif

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	if (!device_is_ready(accel) && !bring_up())
		return;
	for (;;) {
		bool timeout, following;
		unsigned desired;
		int count;
		uint32_t now, first;

#ifdef CONFIG_JANUS_MOTION_IDLE
		if (park) {
			int rc = wait_for_motion();

			park = false;
			boundary = MOTION_RESUME;
			if (rc) {
				LOG_WRN("motion route failed (%d)", rc);
				retries++;
				recovery = rc;
			} else {
				retries = 0;
			}
		}
#endif
		count = recovery;
		if (!count) {
			if (boundary != MOTION_CONTINUE) {
				short_left = INITIAL_MS;
				batch_ms = SHORT_MS;
			}
			timeout = k_sem_take(&ready, K_MSEC(batch_ms * 2)) != 0;
			pm_policy_latency_request_add(&sensor, POWER_SENSOR_LATENCY_US);
			count = drain(samples);
			pm_policy_latency_request_remove(&sensor);
#ifdef CONFIG_JANUS_POWER_STATS
			pmon_motion_batch(count, timeout, batch_ms);
#endif
#ifdef CONFIG_JANUS_MOTION_STATS
			irq += !timeout;
			timeouts += timeout;
#endif
			if (!count && !timeout)
				continue;
		}
		now = SAMPLED_MS();
		if (count <= 0) {
			boundary = MOTION_RESET;
#ifdef CONFIG_JANUS_MOTION_STATS
			errors++;
#endif
			/* A partial bus read loses FIFO alignment. Reset before taking new data. */
			if (++failures > 3) {
				const struct sensor_value stop = { 0 };

				sensor_trigger_set(accel, &watermark, NULL);
				sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ,
						SENSOR_ATTR_SAMPLING_FREQUENCY, &stop);
				LOG_ERR("sampling stopped (%d)", count);
				return;
			}
			LOG_WRN("FIFO discontinuity (%d)", count);
			k_sleep(K_MSEC(20));
			recovery = restart();
			continue;
		}
		failures = 0;
		first = now - (count - 1) * MOTION_SAMPLE_MS;
		/* Ignore dispatch jitter. Re-anchor to uptime as the oscillator drifts. */
		if (boundary == MOTION_CONTINUE &&
		    (uint32_t)(first - next + MOTION_SAMPLE_MS / 2) <= MOTION_SAMPLE_MS)
			first = next;
		next = first + count * MOTION_SAMPLE_MS;
#ifdef CONFIG_JANUS_MOTION_CAPTURE
		capture(samples, count, first, boundary != MOTION_CONTINUE);
#endif
#ifdef CONFIG_JANUS_HEART
		heart_motion(samples, count, first);
#endif
		following = consume && consume(samples, count, first, boundary);
#ifdef CONFIG_JANUS_MOTION_IDLE
		park = retries < 3 &&
		       motion_quiet(&idle, samples, count, boundary != MOTION_CONTINUE) && !staying;
#endif
		boundary = MOTION_CONTINUE;
		/* Stay responsive after the first movement or while a gesture is
		 * forming during a long walk. Use sample time, including on replay. */
		short_left -= MIN(short_left, count * MOTION_SAMPLE_MS);
		if (following || staying)
			short_left = MAX(short_left, FOLLOW_MS);
		desired = short_left ? SHORT_MS : LONG_MS;
		if (!fixed_batch && desired != batch_ms) {
			const struct sensor_value batch = {
				.val1 = desired == LONG_MS ? k_ms_to_ticks_near32(LONG_MS) :
							     k_ms_to_ticks_near32(SHORT_MS),
			};
			int rc = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ,
						 SENSOR_ATTR_BATCH_DURATION, &batch);

			if (!rc)
				batch_ms = desired;
			else if (rc == -ENOTSUP)
				fixed_batch = true;
			else {
				LOG_WRN("cannot change batch duration (%d)", rc);
				recovery = rc;
			}
		}
#ifdef CONFIG_JANUS_MOTION_STATS
		total += count;
		if (now - report >= 1000) {
			const struct motion_sample *s = &samples[count - 1];

			LOG_INF("n=%u irq=%u timeout=%u errors=%u mg=%d,%d,%d", total, irq,
				timeouts, errors, s->x, s->y, s->z);
			report = now;
		}
#endif
	}
}

void motion_hw_stay(bool on)
{
	staying = on;
#ifdef CONFIG_JANUS_MOTION_IDLE
	/* It may be waiting for a movement */
	if (on)
		k_sem_give(&moved);
#endif
}

int motion_hw_start(motion_sink_t sink)
{
	/* The collector brings up a sensor that is not there yet */
	int rc = device_is_ready(accel) ? start() : 0;

	if (rc)
		return rc;
	consume = sink;
	k_thread_create(&worker, stack, K_THREAD_STACK_SIZEOF(stack), collect, NULL, NULL, NULL,
			COLLECT_PRIO, 0, K_NO_WAIT);
	k_thread_name_set(&worker, "motion");
	return 0;
}
#endif
