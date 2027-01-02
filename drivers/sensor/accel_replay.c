// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A sensor device whose samples are a recording, see janus/drivers/sensor/accel_replay.h.
 * accel_player.c knows which sample comes next. This gives it the time: a kernel timer stands for
 * the interrupt line, and the handler runs on the system work queue, as the real sensor's does.
 */
#define DT_DRV_COMPAT janus_accel_replay

#include "accel_player.h"
#include "janus/drivers/sensor/accel_replay.h"
#include "janus/drivers/sim_pulse.h"

#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <= 1, "one replay device only");
BUILD_ASSERT(sizeof(struct accel_frame) == 3 * sizeof(int16_t));

/* How old the last sample of a fast replay is at least: too old for the display to act on */
#define PAST_MS 1000

static struct accel_frame frames[CONFIG_SENSOR_ACCEL_REPLAY_SAMPLES];
static struct accel_span spans[CONFIG_SENSOR_ACCEL_REPLAY_SPANS];
static struct accel_player player;
/* Guards all of this; the timer only sets due and queues the work */
static K_MUTEX_DEFINE(lock);
static const struct device *self;
static const struct sensor_trigger *trigger;
static sensor_trigger_handler_t handler;
static atomic_t due;
/* The uptime of the next interrupt */
static int64_t due_ms;
/* The stream's first position, its uptime, and the uptime its samples are dated from */
static uint32_t origin;
static int64_t origin_ms, dated_ms;
/* What was asked for, and what the stream runs at */
static unsigned speed = 1, stream_speed = 1;
/* The sample fetched last */
static struct accel_frame frame;
static bool fetched;
/* accel_replay_follow() */
static void (*follower)(void);

static void notify(struct k_work *work)
{
	const struct sensor_trigger *trig;
	sensor_trigger_handler_t fn;

	ARG_UNUSED(work);
	k_mutex_lock(&lock, K_FOREVER);
	trig = trigger;
	/* An interrupt from before a change of route counts no more */
	fn = atomic_get(&due) ? handler : NULL;
	k_mutex_unlock(&lock);
	if (fn)
		fn(self, trig);
}

static K_WORK_DEFINE(work, notify);

static void expired(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	atomic_set(&due, 1);
	k_work_submit(&work);
}

static K_TIMER_DEFINE(timer, expired, NULL);

/* Set the timer for the next interrupt; at once if the caller cannot wait for it */
static void arm(bool now)
{
	int64_t at;

	k_timer_stop(&timer);
	atomic_clear(&due);
	due_ms = INT64_MAX;
	if (!handler || !accel_player_due(&player, &at))
		return;
	due_ms = now ? k_uptime_get() :
		       origin_ms + (at - origin) * ACCEL_PLAYER_MS / (int64_t)stream_speed;
	/* One in the past expires at the next tick */
	k_timer_start(&timer, K_TIMEOUT_ABS_MS(MAX(due_ms, 0)), K_NO_WAIT);
}

static int trigger_set(const struct device *dev, const struct sensor_trigger *trig,
		       sensor_trigger_handler_t fn)
{
	bool park = trig->type == SENSOR_TRIG_MOTION;
	int rc = 0;

	ARG_UNUSED(dev);
	if ((!park && trig->type != SENSOR_TRIG_FIFO_WATERMARK) ||
	    trig->chan != SENSOR_CHAN_ACCEL_XYZ)
		return -ENOTSUP;
	k_mutex_lock(&lock, K_FOREVER);
	if (park && fn && !player.running) {
		rc = -EACCES;
	} else {
		trigger = trig;
		handler = fn;
		if (fn)
			accel_player_park(&player, park);
		arm(false);
	}
	k_mutex_unlock(&lock);
	return rc;
}

static void stream(bool on)
{
	bool replay = player.state == ACCEL_ASKED;

	accel_player_stream(&player, on);
	origin = player.now;
	/* As the chip, which takes the first sample a period after it was started */
	origin_ms = dated_ms = k_uptime_get() + ACCEL_PLAYER_MS;
	stream_speed = replay ? speed : 1;
	if (stream_speed > 1)
		dated_ms -=
			(int64_t)(accel_player_end(&player) - origin) * ACCEL_PLAYER_MS + PAST_MS;
	arm(false);
}

static int attr_set(const struct device *dev, enum sensor_channel chan, enum sensor_attribute attr,
		    const struct sensor_value *value)
{
	int rc = 0;

	ARG_UNUSED(dev);
	if (chan != SENSOR_CHAN_ACCEL_XYZ)
		return -ENOTSUP;
	if (attr == SENSOR_ATTR_BATCH_DURATION) {
		uint32_t ms = k_ticks_to_ms_near32(value->val1);

		if (value->val2 || value->val1 <= 0 || !ms || ms % ACCEL_PLAYER_MS ||
		    ms > ACCEL_PLAYER_BATCH_MAX * ACCEL_PLAYER_MS)
			return -EINVAL;
		k_mutex_lock(&lock, K_FOREVER);
		if (!player.running || player.parked) {
			rc = -EACCES;
		} else {
			accel_player_batch(&player, ms / ACCEL_PLAYER_MS);
			arm(false);
		}
		k_mutex_unlock(&lock);
		return rc;
	}
	if (attr != SENSOR_ATTR_SAMPLING_FREQUENCY)
		return -ENOTSUP;
	if (value->val2 || (value->val1 != 0 && value->val1 != MSEC_PER_SEC / ACCEL_PLAYER_MS))
		return -EINVAL;
	k_mutex_lock(&lock, K_FOREVER);
	stream(value->val1 != 0);
	k_mutex_unlock(&lock);
	if (follower)
		follower();
	return 0;
}

/* As accel_replay_now() */
static uint32_t dated(void)
{
	/* The position is past the sample read last */
	return (uint32_t)(dated_ms + ((int64_t)player.now - 1 - origin) * ACCEL_PLAYER_MS);
}

static int fetch(const struct device *dev, enum sensor_channel chan)
{
	uint32_t ms;
	bool rest;
	int rc;

	ARG_UNUSED(dev);
	if (chan != SENSOR_CHAN_ALL && chan != SENSOR_CHAN_ACCEL_XYZ)
		return -ENOTSUP;
	k_mutex_lock(&lock, K_FOREVER);
	/* A reader whose wait timed out finds the batch, too */
	rc = accel_player_fetch(&player, atomic_get(&due) || k_uptime_get() >= due_ms, &frame);
	fetched = !rc;
	if (rc == -EAGAIN)
		arm(false);
	rest = !rc && !player.recorded;
	ms = dated();
	k_mutex_unlock(&lock);
	/* The arm that the light is made by rule for */
	if (IS_ENABLED(CONFIG_SENSOR_SIM_PULSE) && rest)
		sim_pulse_move(ms, frame.mg);
	return rc;
}

static int channel_get(const struct device *dev, enum sensor_channel chan, struct sensor_value *val)
{
	ARG_UNUSED(dev);
	if (chan != SENSOR_CHAN_ACCEL_XYZ)
		return -ENOTSUP;
	if (!fetched)
		return -ENODATA;
	for (int i = 0; i < 3; i++)
		sensor_value_from_micro(&val[i], (int64_t)frame.mg[i] * SENSOR_G / 1000);
	return 0;
}

static int init(const struct device *dev)
{
	self = dev;
	accel_player_init(&player, frames, ARRAY_SIZE(frames), spans, ARRAY_SIZE(spans));
	return 0;
}

static DEVICE_API(sensor, api) = {
	.attr_set = attr_set,
	.sample_fetch = fetch,
	.channel_get = channel_get,
	.trigger_set = trigger_set,
};

SENSOR_DEVICE_DT_INST_DEFINE(0, init, NULL, NULL, NULL, POST_KERNEL, CONFIG_SENSOR_INIT_PRIORITY,
			     &api);

int accel_replay_clear(void)
{
	int rc;

	k_mutex_lock(&lock, K_FOREVER);
	rc = accel_player_clear(&player);
	k_mutex_unlock(&lock);
	return rc;
}

int accel_replay_put(uint32_t at, const int16_t (*mg)[3], size_t n)
{
	int rc;

	k_mutex_lock(&lock, K_FOREVER);
	rc = accel_player_put(&player, at, (const struct accel_frame *)mg, n);
	k_mutex_unlock(&lock);
	return rc;
}

int accel_replay_start(unsigned times)
{
	int rc;

	if (!times || times > ACCEL_REPLAY_SPEED_MAX)
		return -EINVAL;
	k_mutex_lock(&lock, K_FOREVER);
	rc = accel_player_start(&player);
	if (!rc) {
		speed = times;
		arm(true);
	}
	k_mutex_unlock(&lock);
	return rc;
}

void accel_replay_stop(void)
{
	k_mutex_lock(&lock, K_FOREVER);
	if (player.state != ACCEL_REST) {
		accel_player_stop(&player);
		arm(true);
	}
	k_mutex_unlock(&lock);
}

static uint32_t checksum(void)
{
	uint32_t crc = 0;

	for (uint32_t i = 0; i < player.span_count; i++) {
		uint32_t end = i + 1 < player.span_count ? spans[i + 1].first : player.frame_count;
		uint8_t at[4];

		sys_put_le32(spans[i].at, at);
		crc = crc32_ieee_update(crc, at, sizeof(at));
		/* As loaded, little-endian like every target of this */
		crc = crc32_ieee_update(crc, (const uint8_t *)&frames[spans[i].first],
					(end - spans[i].first) * sizeof(*frames));
	}
	return crc;
}

void accel_replay_status(struct accel_replay_status *status, bool crc)
{
	k_mutex_lock(&lock, K_FOREVER);
	*status = (struct accel_replay_status){
		.running = player.state != ACCEL_REST,
		.samples = player.frame_count,
		.spans = player.span_count,
		.room = player.frame_room - player.frame_count,
		.end = accel_player_end(&player),
		.at = player.read,
		.speed = speed,
		.crc = crc ? checksum() : 0,
	};
	k_mutex_unlock(&lock);
}

uint32_t accel_replay_now(void)
{
	uint32_t ms;

	k_mutex_lock(&lock, K_FOREVER);
	ms = dated();
	k_mutex_unlock(&lock);
	return ms;
}

bool accel_replay_last(uint32_t *at)
{
	bool recorded;

	k_mutex_lock(&lock, K_FOREVER);
	recorded = player.recorded;
	if (recorded)
		*at = player.read - 1;
	k_mutex_unlock(&lock);
	return recorded;
}

bool accel_replay_line(struct accel_replay_line *line)
{
	bool plays;

	k_mutex_lock(&lock, K_FOREVER);
	plays = player.state == ACCEL_PLAYING || player.state == ACCEL_ENDING;
	if (plays)
		*line = (struct accel_replay_line){
			.origin = origin,
			.origin_ms = origin_ms,
			.dated_ms = dated_ms,
			.speed = stream_speed,
		};
	k_mutex_unlock(&lock);
	return plays;
}

void accel_replay_follow(void (*changed)(void))
{
	follower = changed;
}
