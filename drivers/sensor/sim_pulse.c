// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A heart rate sensor without hardware, see janus/drivers/sim_pulse.h: the channels, the rate and
 * the trigger of the watch's (bd1688.c), on the system work queue as its own.
 *
 * By rule the same seconds come after each start, for the same settings: what is random is so from
 * the same beginning. A recording has no clock here: where it is the accelerometer's replay says
 * (accel_replay.h), so that both are of the same moment at any speed.
 */
#define DT_DRV_COMPAT janus_sim_pulse

#include "janus/drivers/sim_pulse.h"
#include "janus/drivers/sensor/health.h"
#ifdef CONFIG_SENSOR_ACCEL_REPLAY
#include "janus/drivers/sensor/accel_replay.h"
#endif

#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include <string.h>

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <= 1, "one simulated sensor only");
BUILD_ASSERT(sizeof(struct sim_pulse_second) == (SIM_PULSE_READINGS + 3) * sizeof(uint16_t));

#define PERIOD_MS (MSEC_PER_SEC / SIM_PULSE_READINGS)
/* The readings that the watch's driver takes for another kind (bd1688.c) */
#define SLOT_DARK 6
#define SLOT_LAMP 18
/* Counts: what comes back from skin without a beat, from a table, and what is there without it */
#define SKIN  24000
#define TABLE 300
#define DARK  90
/* The second lamp on both */
#define LAMP	   5000
#define LAMP_TABLE 70
/* In turns a minute */
#define BREATHS	    15
#define STEPS	    108
#define BEATS_LEAST 20
#define BEATS_MOST  300
/* The arm moves the light by a permille with so many mg */
#define MG_A_PERMILLE 20
/* A turn of a phase */
#define TURN 65536U

static K_MUTEX_DEFINE(s_lock);
static const struct device *s_dev;
static const struct sensor_trigger *s_trigger;
static sensor_trigger_handler_t s_handler;
/* As a sitting wearer */
static struct sim_pulse s_rule = {
	.rate = 72, .strength = 20, .breathing = 5, .noise = 20, .skin = true
};
static bool s_on;
/* By rule: when the next second begins, how far the beat is then, in turns, and what is random */
static int64_t s_begin;
static uint32_t s_beat, s_random;
/* What was handed over: a second and when it was, modulo 2^32, or why there are no more */
static struct sim_pulse_second s_done, s_taken;
static uint32_t s_done_ms, s_taken_ms;
static bool s_fresh, s_any;
static int s_error;
static unsigned s_next;

/* When the measurement began */
static int64_t s_since;

#ifdef CONFIG_SENSOR_SIM_PULSE_SECONDS
/* The accelerometer's, which the recording is counted in */
#define SAMPLES	  50
#define SAMPLE_MS 20

static struct sim_pulse_second s_recorded[CONFIG_SENSOR_SIM_PULSE_SECONDS];
static ATOMIC_DEFINE(s_there, CONFIG_SENSOR_SIM_PULSE_SECONDS);
/* Behind the last one that is there, and the next one to play */
static uint32_t s_end, s_at;
/* Which replay that is for: when it began */
static int64_t s_replay;
#endif
/* The last second was a recorded one */
static bool s_playing;

static void tick(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(s_tick, tick);

/* -1000 to 1000: two parabolas, which is near enough to a sine */
static int wave(uint32_t phase)
{
	int x = phase % (TURN / 2);
	int y = (int)((int64_t)x * ((int)TURN / 2 - x) * 4000 / ((int64_t)(TURN / 2) * (TURN / 2)));

	return phase % TURN < TURN / 2 ? y : -y;
}

/* Of so many turns a minute, at this moment */
static uint32_t phase_at(uint32_t ms, unsigned a_minute)
{
	return (uint32_t)((uint64_t)ms * a_minute * TURN / (60 * MSEC_PER_SEC));
}

/* How much blood there is in the skin after this part of a beat, 0 to 1000: up fast, down slowly,
 * and a small second wave as the heart's valve closes */
static int blood(uint32_t phase)
{
	static const int16_t shape[] = { 0,   330, 820, 1000, 960, 850, 720, 610,
					 540, 560, 530, 440,  330, 220, 120, 40 };
	uint32_t at = phase % TURN * ARRAY_SIZE(shape);
	int a = shape[at / TURN], b = shape[(at / TURN + 1) % ARRAY_SIZE(shape)];

	return a + (b - a) * (int)(at % TURN) / (int)TURN;
}

/* -most to most */
static int noise(int most)
{
	s_random = s_random * 1103515245U + 12345U;
	return most ? (int)((s_random >> 8) % (2 * most + 1)) - most : 0;
}

static uint16_t counts(int n)
{
	return CLAMP(n, 0, JANUS_SENSOR_NO_READING - 1);
}

/* The light at a moment, on the beat there is then */
static uint16_t reading(const struct sim_pulse *r, uint32_t ms)
{
	int64_t millionths;

	if (!r->skin)
		return counts(DARK + TABLE + noise(r->noise));
	/* The more blood, the less light comes back */
	millionths = (int64_t)wave(phase_at(ms, BREATHS)) * r->breathing -
		     (int64_t)blood(s_beat) * r->strength +
		     (int64_t)wave(phase_at(ms, STEPS)) * r->movement / MG_A_PERMILLE;
	return counts(DARK + SKIN + (int)(SKIN * millionths / 1000000) + noise(r->noise));
}

/* The next second by rule */
static void make(struct sim_pulse_second *s)
{
	const struct sim_pulse *r = &s_rule;

	for (unsigned i = 0; i < SIM_PULSE_READINGS; i++) {
		uint32_t ms = (uint32_t)s_begin + i * PERIOD_MS;
		int rate = r->rate * (1000 + wave(phase_at(ms, BREATHS)) * 2 * r->breathing / 1000);

		s->light[i] = i == SLOT_DARK || i == SLOT_LAMP ? JANUS_SENSOR_NO_READING :
								 reading(r, ms);
		s_beat += (uint32_t)((uint64_t)rate * PERIOD_MS * TURN / (60 * 1000 * 1000));
	}
	s->dark = counts(DARK + noise(r->noise / 4));
	s->lamp = counts(DARK + (r->skin ? LAMP : LAMP_TABLE) + noise(r->noise / 4));
	s->skin = r->skin;
}

void sim_pulse_move(uint32_t ms, int16_t mg[3])
{
	int swing;

	k_mutex_lock(&s_lock, K_FOREVER);
	swing = s_rule.movement;
	k_mutex_unlock(&s_lock);
	if (!swing)
		return;
	/* Forward and back with every other step, up and down with each */
	mg[0] = CLAMP(mg[0] + swing * wave(phase_at(ms, STEPS / 2)) / 1000, -4000, 4000);
	mg[2] = CLAMP(mg[2] + swing / 2 * wave(phase_at(ms, STEPS)) / 1000, -4000, 4000);
}

/* ---- the recording */

#ifdef CONFIG_SENSOR_SIM_PULSE_SECONDS
void sim_pulse_clear(void)
{
	k_mutex_lock(&s_lock, K_FOREVER);
	memset(s_there, 0, sizeof(s_there));
	s_end = 0;
	k_mutex_unlock(&s_lock);
}

int sim_pulse_put(uint32_t at, const struct sim_pulse_second *seconds, size_t n)
{
	if (at >= ARRAY_SIZE(s_recorded) || n > ARRAY_SIZE(s_recorded) - at)
		return -ENOSPC;
	k_mutex_lock(&s_lock, K_FOREVER);
	for (size_t i = 0; i < n; i++) {
		s_recorded[at + i] = seconds[i];
		atomic_set_bit(s_there, at + i);
	}
	s_end = MAX(s_end, at + n);
	k_mutex_unlock(&s_lock);
	return 0;
}

uint32_t sim_pulse_recorded(uint32_t *crc)
{
	uint32_t n = 0, sum = 0;

	k_mutex_lock(&s_lock, K_FOREVER);
	for (uint32_t i = 0; i < s_end; i++) {
		uint8_t at[4];

		if (!atomic_test_bit(s_there, i))
			continue;
		n++;
		if (crc == NULL)
			continue;
		sys_put_le32(i, at);
		sum = crc32_ieee_update(sum, at, sizeof(at));
		/* As loaded, little-endian like every target of this */
		sum = crc32_ieee_update(sum, (const uint8_t *)&s_recorded[i],
					sizeof(s_recorded[i]));
	}
	k_mutex_unlock(&s_lock);
	if (crc != NULL)
		*crc = sum;
	return n;
}

/* The uptime that the last sample of a second of the recording is taken at, as fast as it is
 * played. The replay ends with the last one of all */
static int64_t over(const struct accel_replay_line *line, uint32_t second)
{
	int64_t last = (int64_t)(second + 1) * SAMPLES - 1;

	return line->origin_ms + (last - line->origin) * SAMPLE_MS / (int64_t)line->speed;
}

/*
 * The recorded second that is over by now, if there is one; and when there will be something to
 * do. False if none is to be played now or later
 */
static bool play(int64_t now, bool *made, int64_t *due)
{
	struct accel_replay_line line;

	if (!s_end || !accel_replay_line(&line))
		return false;
	if (s_replay != line.origin_ms) {
		int64_t missed = MAX(s_since - line.origin_ms, 0) * line.speed / SAMPLE_MS;

		/* From its beginning, or the next one if it went on when this measurement began */
		s_at = DIV_ROUND_UP(line.origin + missed, SAMPLES);
		s_replay = line.origin_ms;
	}
	if (s_at < s_end && now >= over(&line, s_at)) {
		if (atomic_test_bit(s_there, s_at)) {
			s_done = s_recorded[s_at];
		} else {
			/* And skin as in the one before, which the watch's driver would say too */
			memset(s_done.light, 0xff, sizeof(s_done.light));
			s_done.dark = s_done.lamp = JANUS_SENSOR_NO_READING;
		}
		s_done_ms = (uint32_t)(line.dated_ms +
				       ((int64_t)s_at * SAMPLES - line.origin) * SAMPLE_MS);
		s_at++;
		*made = true;
	}
	if (s_at >= s_end && !*made)
		return false;
	s_playing = true;
	*due = s_at < s_end ? over(&line, s_at) : now;
	return true;
}

/* A replay began or ended, on the thread of whoever reads the accelerometer */
static void replays(void)
{
	(void)k_work_reschedule(&s_tick, K_NO_WAIT);
}
#else
void sim_pulse_clear(void)
{
}

int sim_pulse_put(uint32_t at, const struct sim_pulse_second *seconds, size_t n)
{
	ARG_UNUSED(at);
	ARG_UNUSED(seconds);
	ARG_UNUSED(n);
	return -ENOSPC;
}

uint32_t sim_pulse_recorded(uint32_t *crc)
{
	if (crc != NULL)
		*crc = 0;
	return 0;
}

static bool play(int64_t now, bool *made, int64_t *due)
{
	ARG_UNUSED(now);
	ARG_UNUSED(made);
	ARG_UNUSED(due);
	return false;
}
#endif

/* ---- the sensor */

void sim_pulse_set(const struct sim_pulse *rule)
{
	k_mutex_lock(&s_lock, K_FOREVER);
	s_rule = *rule;
	s_rule.rate = CLAMP(rule->rate, BEATS_LEAST, BEATS_MOST);
	k_mutex_unlock(&s_lock);
}

bool sim_pulse_get(struct sim_pulse *rule)
{
	bool on;

	k_mutex_lock(&s_lock, K_FOREVER);
	*rule = s_rule;
	on = s_on;
	k_mutex_unlock(&s_lock);
	return on;
}

/* The same of the rule, which always has a next second */
static void go_by_rule(int64_t now, bool *made, int64_t *due)
{
	/* From here on, and not since the rule was left */
	if (s_playing)
		s_begin = now;
	s_playing = false;
	if (now >= s_begin + MSEC_PER_SEC) {
		s_done_ms = (uint32_t)s_begin;
		make(&s_done);
		s_begin += MSEC_PER_SEC;
		*made = true;
	}
	*due = s_begin + MSEC_PER_SEC;
}

/* A second is over, or something changed: on the system work queue, as the watch's driver tells */
static void tick(struct k_work *work)
{
	const struct sensor_trigger *trigger;
	sensor_trigger_handler_t handler;
	int64_t now, due;
	bool made = false;

	ARG_UNUSED(work);
	k_mutex_lock(&s_lock, K_FOREVER);
	now = k_uptime_get();
	if (s_on && s_rule.error) {
		s_error = s_rule.error;
		s_on = false;
		made = true;
	} else if (s_on) {
		if (!play(now, &made, &due))
			go_by_rule(now, &made, &due);
		(void)k_work_schedule(&s_tick, K_TIMEOUT_ABS_MS(due));
	}
	if (made)
		s_fresh = !s_error;
	trigger = s_trigger;
	handler = made ? s_handler : NULL;
	k_mutex_unlock(&s_lock);
	if (handler != NULL)
		handler(s_dev, trigger);
}

static int trigger_set(const struct device *dev, const struct sensor_trigger *trig,
		       sensor_trigger_handler_t handler)
{
	ARG_UNUSED(dev);
	if (trig->type != SENSOR_TRIG_FIFO_WATERMARK || trig->chan != SENSOR_CHAN_GREEN)
		return -ENOTSUP;
	k_mutex_lock(&s_lock, K_FOREVER);
	s_trigger = trig;
	s_handler = handler;
	k_mutex_unlock(&s_lock);
	return 0;
}

static int attr_set(const struct device *dev, enum sensor_channel chan, enum sensor_attribute attr,
		    const struct sensor_value *value)
{
	int rc = 0;

	ARG_UNUSED(dev);
	if ((chan != SENSOR_CHAN_GREEN && chan != SENSOR_CHAN_ALL) ||
	    attr != SENSOR_ATTR_SAMPLING_FREQUENCY)
		return -ENOTSUP;
	if (value->val2 || (value->val1 != 0 && value->val1 != SIM_PULSE_READINGS))
		return -EINVAL;
	k_mutex_lock(&s_lock, K_FOREVER);
	if (!value->val1) {
		s_on = s_fresh = false;
		s_error = 0;
		(void)k_work_cancel_delayable(&s_tick);
	} else if (s_rule.error) {
		rc = s_rule.error;
	} else if (!s_on) {
		s_on = true;
		s_fresh = false;
		s_error = 0;
		s_since = s_begin = k_uptime_get();
		s_beat = 0;
		s_random = 1;
		s_playing = false;
#ifdef CONFIG_SENSOR_SIM_PULSE_SECONDS
		s_replay = 0;
#endif
		(void)k_work_reschedule(&s_tick, K_NO_WAIT);
	}
	k_mutex_unlock(&s_lock);
	return rc;
}

static int fetch(const struct device *dev, enum sensor_channel chan)
{
	int rc = 0;

	ARG_UNUSED(dev);
	if (chan != SENSOR_CHAN_ALL)
		return -ENOTSUP;
	k_mutex_lock(&s_lock, K_FOREVER);
	if (s_error) {
		rc = s_error;
	} else if (!s_fresh) {
		rc = -EAGAIN;
	} else {
		s_taken = s_done;
		s_taken_ms = s_done_ms;
		s_next = 0;
		s_any = true;
	}
	s_error = 0;
	s_fresh = false;
	k_mutex_unlock(&s_lock);
	return rc;
}

static int channel_get(const struct device *dev, enum sensor_channel chan, struct sensor_value *val)
{
	ARG_UNUSED(dev);
	if (!s_any)
		return -ENODATA;
	val->val2 = 0;
	switch ((int)chan) {
	case SENSOR_CHAN_GREEN:
		if (s_next == SIM_PULSE_READINGS)
			return -ENODATA;
		val->val1 = s_taken.light[s_next++];
		return 0;
	case SENSOR_CHAN_AMBIENT_LIGHT:
		val->val1 = s_taken.dark;
		return 0;
	case SENSOR_CHAN_PROX:
		val->val1 = s_taken.skin != 0;
		return 0;
	case JANUS_SENSOR_CHAN_SECOND_LAMP:
		val->val1 = s_taken.lamp;
		return 0;
	case JANUS_SENSOR_CHAN_UPTIME:
		val->val1 = s_taken_ms / MSEC_PER_SEC;
		val->val2 = s_taken_ms % MSEC_PER_SEC * USEC_PER_MSEC;
		return 0;
	default:
		return -ENOTSUP;
	}
}

static int init(const struct device *dev)
{
	s_dev = dev;
#ifdef CONFIG_SENSOR_SIM_PULSE_SECONDS
	accel_replay_follow(replays);
#endif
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
