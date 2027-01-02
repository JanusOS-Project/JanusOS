// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate sensor without hardware, as the heart rate's backend reads it
 * (services/health/heart_hw.h): the pulse is the one that was set, and a recording of light and
 * movement comes back as it was put, both of the same moment, at any speed.
 */
#include "../common/check.h"

#include "health/heart_hw.h"
#include "health/zephyr/heart.h"

#include "janus/drivers/sensor/accel_replay.h"
#include "janus/drivers/sensor/health.h"
#include "janus/drivers/sim_pulse.h"

#include <zephyr/kernel.h>

#include <limits.h>
#include <stdlib.h>

int test_failures;

/* Of the recording, one of them without a reading */
#define SECONDS 30
#define HOLE	12

struct told {
	struct heart_second s;
	struct heart_extra extra;
	int err;
	bool failed;
};

K_MSGQ_DEFINE(s_told, sizeof(struct told), 64, 4);
static const struct sim_pulse s_calm = { .rate = 72, .strength = 20, .skin = true };

static void sink(const struct heart_second *s, int err, void *user)
{
	static struct told t;

	ARG_UNUSED(user);
	t = (struct told){ .err = err, .failed = s == NULL };
	if (s != NULL) {
		t.s = *s;
		t.extra = *heart_extra();
	}
	CHECK_EQ(k_msgq_put(&s_told, &t, K_NO_WAIT), 0);
}

static const struct told *next(int ms)
{
	static struct told t;

	if (k_msgq_get(&s_told, &t, K_MSEC(ms)) != 0)
		t = (struct told){ .err = -ENOMSG, .failed = true };
	return &t;
}

static void start(const struct sim_pulse *rule)
{
	sim_pulse_set(rule);
	k_msgq_purge(&s_told);
	CHECK_EQ(heart_hw_start(sink, NULL), 0);
}

/* The beats of some seconds: each time the light falls through its middle by more than the noise */
static unsigned beats(unsigned seconds, int *least, int *most)
{
	static uint16_t light[60 * PULSE_HZ];
	unsigned n = 0, found = 0;
	bool low = false;
	int middle;

	*least = INT_MAX;
	*most = 0;
	for (unsigned i = 0; i < seconds; i++) {
		const struct told *t = next(1500);

		CHECK(!t->failed);
		for (unsigned k = 0; k < PULSE_HZ; k++) {
			if (t->s.pulse.light[k] == PULSE_MISSING)
				continue;
			light[n++] = t->s.pulse.light[k];
			*least = MIN(*least, t->s.pulse.light[k]);
			*most = MAX(*most, t->s.pulse.light[k]);
		}
	}
	CHECK_EQ(n, seconds * (PULSE_HZ - 2));
	middle = (*least + *most) / 2;
	for (unsigned i = 0; i < n; i++) {
		if (!low && light[i] < middle - (*most - *least) / 10) {
			low = true;
			found++;
		} else if (low && light[i] > middle + (*most - *least) / 10) {
			low = false;
		}
	}
	return found;
}

static void test_rule(void)
{
	static const uint16_t rates[] = { 40, 72, 120, 200 };
	struct sim_pulse rule = s_calm, now;
	const struct told *t;
	static struct told first;
	int least, most;
	uint32_t at;

	CHECK(!sim_pulse_get(&now));
	for (unsigned i = 0; i < ARRAY_SIZE(rates); i++) {
		rule.rate = rates[i];
		start(&rule);
		CHECK(sim_pulse_get(&now));
		CHECK_EQ(now.rate, rates[i]);
		CHECK(abs((int)beats(30, &least, &most) - rates[i] / 2) <= 1);
		/* 20 permille of what the skin sends back */
		CHECK(most - least > 400 && most - least < 500);
		heart_hw_stop();
		CHECK(!sim_pulse_get(&now));
	}

	/* The same settings give the same seconds, noise and all */
	rule = s_calm;
	rule.noise = 50;
	start(&rule);
	first = *next(1500);
	heart_hw_stop();
	start(&rule);
	t = next(1500);
	CHECK(memcmp(t->s.pulse.light, first.s.pulse.light, sizeof(first.s.pulse.light)) == 0);
	CHECK(t->s.skin);
	CHECK_EQ(t->extra.held, 0);
	/* On a table: no beat, little light, and it says so */
	at = t->s.at_ms;
	rule.skin = false;
	rule.noise = 5;
	sim_pulse_set(&rule);
	t = next(1500);
	CHECK(!t->s.skin);
	CHECK_EQ(t->s.at_ms, at + 1000);
	CHECK(t->s.pulse.light[0] < 500);
	CHECK(t->extra.lamp < 200 && t->extra.dark < 100);
	heart_hw_stop();

	/* An arm that swings is in the light and in the movement of the same second */
	rule = s_calm;
	rule.strength = 0;
	rule.movement = 800;
	start(&rule);
	CHECK(abs((int)beats(30, &least, &most) - 54) <= 1);
	CHECK(most - least > 1800);
	t = next(1500);
	least = INT_MAX;
	most = INT_MIN;
	for (unsigned i = 0; i < PULSE_MOTION_HZ; i++) {
		least = MIN(least, t->s.pulse.motion[i].z);
		most = MAX(most, t->s.pulse.motion[i].z);
	}
	CHECK(least < 650 && most > 1350);
	heart_hw_stop();

	/* An error ends it, and none begins until it is taken back */
	start(&s_calm);
	CHECK(!next(1500)->failed);
	rule = s_calm;
	rule.error = -EIO;
	sim_pulse_set(&rule);
	CHECK_EQ(next(1500)->err, -EIO);
	CHECK_EQ(next(3000)->err, -ENOMSG);
	CHECK_EQ(heart_hw_start(sink, NULL), -EIO);
	start(&s_calm);
	CHECK(!next(1500)->failed);
	heart_hw_stop();
	rule.error = 0;
	rule.rate = 5;
	sim_pulse_set(&rule);
	(void)sim_pulse_get(&now);
	CHECK_EQ(now.rate, 20);
}

/* What was recorded in a second: each value tells which one it is */
static void recorded(unsigned n, struct sim_pulse_second *s)
{
	for (unsigned i = 0; i < SIM_PULSE_READINGS; i++)
		s->light[i] = i == 6 || i == 18 ? JANUS_SENSOR_NO_READING : 1000 + n * 100 + i;
	s->dark = n;
	s->lamp = 500 + n;
	s->skin = n % 2;
}

static void load(void)
{
	static struct sim_pulse_second s;

	CHECK_EQ(accel_replay_clear(), 0);
	sim_pulse_clear();
	CHECK_EQ(sim_pulse_recorded(NULL), 0);
	for (unsigned n = 0; n < SECONDS; n++) {
		if (n == HOLE)
			continue;
		for (unsigned i = 0; i < PULSE_MOTION_HZ; i++) {
			const int16_t mg[1][3] = { { n, i, 1000 } };

			CHECK_EQ(accel_replay_put(n * PULSE_MOTION_HZ + i, mg, 1), 0);
		}
		recorded(n, &s);
		CHECK_EQ(sim_pulse_put(n, &s, 1), 0);
		/* A second time, as after an answer that did not come */
		CHECK_EQ(sim_pulse_put(n, &s, 1), 0);
	}
	CHECK_EQ(sim_pulse_recorded(NULL), SECONDS - 1);
	CHECK_EQ(sim_pulse_put(39, &s, 2), -ENOSPC);
	CHECK_EQ(sim_pulse_put(UINT32_MAX, &s, 1), -ENOSPC);
}

/* Second n as it was put, light and movement */
static void check_recorded(const struct told *t, unsigned n, uint32_t at)
{
	static struct sim_pulse_second s;

	recorded(n, &s);
	CHECK_EQ(t->s.at_ms, at);
	if (n == HOLE) {
		for (unsigned i = 0; i < PULSE_HZ; i++)
			CHECK_EQ(t->s.pulse.light[i], PULSE_MISSING);
		CHECK_EQ(t->extra.dark, PULSE_MISSING);
		CHECK_EQ(t->s.skin, (n - 1) % 2);
		return;
	}
	CHECK(memcmp(t->s.pulse.light, s.light, sizeof(s.light)) == 0);
	CHECK_EQ(t->extra.dark, s.dark);
	CHECK_EQ(t->extra.lamp, s.lamp);
	CHECK_EQ(t->s.skin, s.skin);
	CHECK_EQ(t->extra.held, 0);
	for (unsigned i = 0; i < PULSE_MOTION_HZ; i++) {
		CHECK_EQ(t->s.pulse.motion[i].x, n);
		CHECK_EQ(t->s.pulse.motion[i].y, i);
	}
}

static void test_recording(unsigned speed)
{
	const struct told *t;
	uint32_t at;

	/* By the rule until then */
	start(&s_calm);
	t = next(1500);
	CHECK(t->s.pulse.light[0] > 20000);
	k_msleep(300);
	CHECK_EQ(accel_replay_start(speed), 0);
	t = next(1500);
	at = t->s.at_ms;
	for (unsigned n = 0; n < SECONDS; n++) {
		if (n != 0)
			t = next(1500);
		check_recorded(t, n, at + n * 1000);
	}
	/* And by it again */
	t = next(2500);
	CHECK(!t->failed);
	CHECK(t->s.pulse.light[0] > 20000);
	t = next(1500);
	CHECK(t->s.pulse.light[0] > 20000);
	heart_hw_stop();
	CHECK_EQ(next(2500)->err, -ENOMSG);
}

/* A measurement that begins while it plays is given what is left, from a whole second on */
static void test_late(void)
{
	struct accel_replay_status status;
	const struct told *t;
	unsigned n;

	CHECK_EQ(accel_replay_start(1), 0);
	k_msleep(5300);
	start(&s_calm);
	t = next(2500);
	n = t->extra.dark;
	CHECK_EQ(n, 6);
	check_recorded(t, n, t->s.at_ms);
	heart_hw_stop();
	accel_replay_stop();
	k_msleep(500);
	accel_replay_status(&status, false);
	CHECK(!status.running);
	sim_pulse_clear();
	start(&s_calm);
	CHECK_EQ(accel_replay_start(1), 0);
	/* Without light in the recording the rule goes on */
	for (unsigned i = 0; i < 4; i++)
		CHECK(next(1500)->s.pulse.light[0] > 20000);
	heart_hw_stop();
}

static bool moves(const struct motion_sample *s, unsigned count, uint32_t first,
		  enum motion_boundary boundary)
{
	ARG_UNUSED(s);
	ARG_UNUSED(count);
	ARG_UNUSED(first);
	ARG_UNUSED(boundary);
	return false;
}

int main(void)
{
	CHECK_EQ(motion_hw_start(moves), 0);
	CHECK(heart_hw_present());
	test_rule();
	load();
	test_recording(1);
	test_recording(20);
	test_late();
	printf("%d failure(s)\n", test_failures);
	exit(test_failures ? 1 : 0);
	return 0;
}
