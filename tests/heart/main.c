// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate's backend: light and movement of the same second, in order, as long as it is on,
 * and an error once if the sensor fails. Both chips are emulated, and what each measures tells
 * when it was taken, so that a sample in a wrong place is seen.
 */
#include "../common/check.h"
#include "accel.h"

#include "health/heart_hw.h"
#include "health/zephyr/heart.h"

#include "janus/drivers/emul_bd1688.h"

#include <zephyr/device.h>
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>

#include <limits.h>
#include <stdlib.h>

int test_failures;

#define HEART	  DT_ALIAS(heart0)
#define PERIOD_MS (1000 / PULSE_HZ)
#define GREEN	  10000
#define DARK	  90
#define LAMP	  5000
#define LONG	  40000
/* The driver's two readings of another kind (drivers/sensor/bd1688.c) */
#define SLOT_DARK 6
#define SLOT_LAMP 18
/* From the end of a second until the sink has it: a batch of the accelerometer's */
#define LATEST_MS  ((int)(4 * MOTION_SAMPLE_MS + 5))
#define TAKEN_MASK 0xffffff

static const struct emul *const s_chip = EMUL_DT_GET(HEART);
static const struct gpio_dt_spec s_lamp = GPIO_DT_SPEC_GET(HEART, lamp_gpios);

struct told {
	struct heart_second s;
	struct heart_extra extra;
	uint32_t ms;
	int err;
	bool failed;
};

K_MSGQ_DEFINE(s_told, sizeof(struct told), 20, 4);
static int s_user;
static volatile bool s_inside;
/* The sink takes so long */
static volatile unsigned s_slow_ms;
/* And calls these at its end */
static volatile bool s_stops, s_starts;

static bool dark(void)
{
	return !gpio_emul_output_get(s_lamp.port, s_lamp.pin) && !emul_bd1688_get(s_chip, 0x80) &&
	       !emul_bd1688_get(s_chip, 0x83);
}

static void sink(const struct heart_second *s, int err, void *user)
{
	/* Not on the stack, which is measured */
	static struct told t;

	t = (struct told){ .ms = k_uptime_get_32(), .err = err, .failed = s == NULL };
	s_inside = true;
	CHECK(user == &s_user);
	CHECK(strcmp(k_thread_name_get(k_current_get()), "heart") == 0);
	if (s != NULL) {
		t.s = *s;
		t.extra = *heart_extra();
	}
	CHECK_EQ(k_msgq_put(&s_told, &t, K_NO_WAIT), 0);
	if (s_slow_ms)
		k_msleep(s_slow_ms);
	if (s_stops || s == NULL) {
		heart_hw_stop();
		/* A chip that hears nothing stays lit, and is told again */
		CHECK(s == NULL || dark());
	}
	if (s_starts) {
		s_starts = false;
		CHECK_EQ(heart_hw_start(sink, user), 0);
	}
	s_inside = false;
}

/* What it was told next, until the one after that; -ENOMSG for nothing within this time */
static const struct told *next(int ms)
{
	static struct told t;

	if (k_msgq_get(&s_told, &t, K_MSEC(ms)) != 0)
		t = (struct told){ .err = -ENOMSG, .failed = true };
	return &t;
}

#ifndef HEART_ABSENT
/* How long after its end the sink was called, in ms: a little before it, if no movement is waited
 * for, as the last reading's light was counted by then */
static int late(const struct told *t)
{
	return (int32_t)(t->ms - t->s.at_ms - 1000);
}

static void rising(int64_t us, uint32_t *green, uint32_t *lamp, uint32_t *ambient)
{
	*green = GREEN + us / 1000 % LONG;
	*lamp = LAMP;
	*ambient = DARK;
}

static void table(int64_t us, uint32_t *green, uint32_t *lamp, uint32_t *ambient)
{
	rising(us, green, lamp, ambient);
	*lamp = 70;
}

/* What a reading may be off by: more, if the transfers before it take time */
static int s_light_by = 2;

/* Each reading and each sample but the first ones from the moment its place stands for. by is what
 * the accelerometer's may be off by */
static void check_second(const struct told *t, unsigned first, int by)
{
	const struct pulse_second *p = &t->s.pulse;

	CHECK(!t->failed);
	for (unsigned i = 0; i < PULSE_HZ; i++) {
		int want = (t->s.at_ms + i * PERIOD_MS) % LONG;
		int off = (p->light[i] - GREEN - DARK - want + LONG + LONG / 2) % LONG - LONG / 2;

		if (i == SLOT_DARK || i == SLOT_LAMP)
			CHECK_EQ(p->light[i], PULSE_MISSING);
		else
			CHECK(abs(off) <= s_light_by);
	}
	CHECK_EQ(t->extra.dark, DARK);
	for (unsigned i = first; i < PULSE_MOTION_HZ; i++) {
		int off = sign_extend(
			(accel_taken(&p->motion[i]) - (t->s.at_ms + i * MOTION_SAMPLE_MS)) &
				TAKEN_MASK,
			23);

		if (abs(off) > by) {
			printf("sample %u is %d ms off\n", i, off);
			CHECK(false);
		}
	}
}

/* A clock of its own each, and nothing runs away */
static void test_stream(unsigned permille)
{
	uint32_t at = 0;

	accel_speed(permille);
	CHECK_EQ(heart_hw_start(sink, &s_user), 0);
	CHECK_EQ(heart_hw_start(sink, &s_user), -EBUSY);
	for (unsigned n = 0; n < 30; n++) {
		const struct told *t = next(1500);

		/* The collector may have had long batches until now, and no gap */
		CHECK_EQ(t->extra.held, 0);
		CHECK(t->s.skin);
		check_second(t, 0, 22);
		if (n != 0)
			CHECK_EQ(t->s.at_ms, at + 1000);
		at = t->s.at_ms;
		CHECK(late(t) <= LATEST_MS);
		if (n > 1)
			CHECK_EQ(accel_batch(), 4);
	}
	heart_hw_stop();
	CHECK(dark());
	accel_speed(1000);
	CHECK_EQ(next(1500)->err, -ENOMSG);
}

/* The same with transfers that take as long as the watch's, of which the accelerometer's hold up
 * the others: nothing is missing */
static void test_bus(void)
{
	emul_bd1688_takes(s_chip, 350);
	accel_takes(350);
	s_light_by = 4;
	test_stream(1000);
	test_stream(980);
	s_light_by = 2;
	accel_takes(0);
	emul_bd1688_takes(s_chip, 0);
}

/* A watch on a table, whose accelerometer waits for a movement: not while the light is on */
static void test_still(void)
{
	unsigned before;
	const struct told *t;

	accel_still(true);
	k_msleep(6000);
	CHECK(accel_waits());
	emul_bd1688_reset_counts(s_chip);
	before = accel_transfers();
	k_msleep(60000);
	CHECK_EQ(accel_transfers(), before);
	CHECK_EQ(emul_bd1688_counts(s_chip).transfers, 0);
	emul_bd1688_light(s_chip, table);
	CHECK_EQ(heart_hw_start(sink, &s_user), 0);
	for (unsigned n = 0; n < 10; n++) {
		t = next(1500);
		CHECK(!t->failed);
		CHECK(!t->s.skin);
		CHECK(late(t) <= LATEST_MS);
		/* It wakes up after the light does, by a batch */
		CHECK(t->extra.held <= (n == 0 ? 5 : 0));
		CHECK(!accel_waits());
	}
	heart_hw_stop();
	k_msleep(6000);
	CHECK(accel_waits());
	before = accel_transfers();
	k_msleep(60000);
	CHECK_EQ(accel_transfers(), before);
	emul_bd1688_light(s_chip, rising);
	accel_still(false);
	k_msleep(1000);
	CHECK(!accel_waits());
}

/* From another thread while the sink runs: it waits for it, and then nothing comes */
static void test_stop(void)
{
	s_slow_ms = 50;
	CHECK_EQ(heart_hw_start(sink, &s_user), 0);
	CHECK(!next(1500)->failed);
	CHECK(s_inside);
	heart_hw_stop();
	CHECK(!s_inside);
	CHECK(dark());
	CHECK_EQ(next(5000)->err, -ENOMSG);
	s_slow_ms = 0;
	/* And with a second that waits for its movement or is on its way, at any moment */
	for (unsigned ms = 980; ms < 1180; ms += 7) {
		CHECK_EQ(heart_hw_start(sink, &s_user), 0);
		k_msleep(ms);
		heart_hw_stop();
		CHECK(dark());
		k_msgq_purge(&s_told);
		CHECK_EQ(next(300)->err, -ENOMSG);
	}
	heart_hw_stop();

	/* From the sink */
	s_stops = true;
	CHECK_EQ(heart_hw_start(sink, &s_user), 0);
	CHECK(!next(1500)->failed);
	CHECK_EQ(next(3000)->err, -ENOMSG);
	CHECK(dark());
	s_starts = true;
	CHECK_EQ(heart_hw_start(sink, &s_user), 0);
	for (unsigned n = 0; n < 2; n++) {
		const struct told *t = next(1500);

		check_second(t, 0, 22);
	}
	CHECK_EQ(next(3000)->err, -ENOMSG);
	s_stops = false;
}

static void test_failures_of_sensor(void)
{
	const struct device *dev = DEVICE_DT_GET(HEART);
	const struct sensor_value none = { 0 };
	const struct told *t;

	CHECK_EQ(heart_hw_start(sink, &s_user), 0);
	CHECK(!next(1500)->failed);
	emul_bd1688_fail(s_chip, 0, UINT_MAX, EMUL_BD1688_LOST, 0);
	t = next(2500);
	CHECK(t->failed);
	CHECK_EQ(t->err, -EIO);
	CHECK_EQ(next(3000)->err, -ENOMSG);
	/* The bus's error, and it can be tried again */
	CHECK_EQ(heart_hw_start(sink, &s_user), -EIO);
	CHECK_EQ(heart_hw_start(sink, &s_user), -EIO);
	emul_bd1688_fail(s_chip, 0, 0, EMUL_BD1688_LOST, 0);
	k_msleep(1100);
	CHECK(dark());
	CHECK_EQ(heart_hw_start(sink, &s_user), 0);
	t = next(1500);
	check_second(t, 0, 22);

	/* Ended by somebody else, as a suspend does, and it says nothing */
	CHECK_EQ(sensor_attr_set(dev, SENSOR_CHAN_GREEN, SENSOR_ATTR_SAMPLING_FREQUENCY, &none), 0);
	t = next(6000);
	CHECK(t->failed);
	CHECK_EQ(t->err, -ETIMEDOUT);
	CHECK_EQ(next(7000)->err, -ENOMSG);
}

/* A sink that takes too long loses seconds and no order */
static void test_slow(void)
{
	uint32_t at;
	const struct told *t;

	CHECK_EQ(heart_hw_start(sink, &s_user), 0);
	s_slow_ms = 7000;
	t = next(1500);
	at = t->s.at_ms;
	k_msleep(100);
	s_slow_ms = 0;
	t = next(7500);
	check_second(t, PULSE_MOTION_HZ, 0);
	/* Of seven the last four are there */
	CHECK_EQ(t->s.at_ms, at + 4000);
	at = t->s.at_ms;
	for (unsigned n = 0; n < 6; n++, at = t->s.at_ms) {
		t = next(1500);
		CHECK_EQ(t->s.at_ms, at + 1000);
		check_second(t, n < 1 ? PULSE_MOTION_HZ : 0, 22);
	}
	heart_hw_stop();
}

/* The accelerometer ends: one second waits for it, and those after it do not */
static void test_no_movement(void)
{
	struct motion_sample last;
	const struct told *t;

	CHECK_EQ(heart_hw_start(sink, &s_user), 0);
	CHECK_EQ(next(1500)->extra.held, 0);
	t = next(1500);
	k_msleep(500);
	accel_gone();
	t = next(3500);
	CHECK(t->extra.held > 15 && t->extra.held < 40);
	CHECK(late(t) >= 1950 && late(t) <= 2050);
	last = t->s.pulse.motion[PULSE_MOTION_HZ - 1];
	for (unsigned n = 0; n < 8; n++) {
		t = next(3100);
		CHECK_EQ(t->extra.held, PULSE_MOTION_HZ);
		for (unsigned i = 0; i < PULSE_MOTION_HZ; i++)
			CHECK(memcmp(&t->s.pulse.motion[i], &last, sizeof(last)) == 0);
	}
	CHECK(late(t) <= LATEST_MS);
	heart_hw_stop();
}

static void stack_of(const struct k_thread *thread, void *user)
{
	size_t unused;

	ARG_UNUSED(user);
	if (strcmp(k_thread_name_get((k_tid_t)thread), "heart") == 0 &&
	    k_thread_stack_space_get(thread, &unused) == 0)
		printf("stack: %zu of %zu bytes used, by the sink of this test too\n",
		       thread->stack_info.size - unused, thread->stack_info.size);
}
#endif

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
	/* Before anybody asked whether there is one */
	heart_hw_stop();
	CHECK(!device_is_ready(DEVICE_DT_GET(HEART)));
#ifdef HEART_ABSENT
	emul_bd1688_fail(s_chip, 0, UINT_MAX, EMUL_BD1688_LOST, 0);
	CHECK(!heart_hw_present());
	CHECK_EQ(heart_hw_start(sink, &s_user), -ENODEV);
	/* And it stays like that */
	emul_bd1688_fail(s_chip, 0, 0, EMUL_BD1688_LOST, 0);
	emul_bd1688_reset_counts(s_chip);
	CHECK(!heart_hw_present());
	CHECK_EQ(heart_hw_start(sink, &s_user), -ENODEV);
	CHECK_EQ(emul_bd1688_counts(s_chip).transfers, 0);
	heart_hw_stop();
	CHECK_EQ(next(3000)->err, -ENOMSG);
	CHECK(dark());
#else
	/* Left on by a program that ended in the middle */
	emul_bd1688_set(s_chip, 0x83, 0x0f);
	emul_bd1688_set(s_chip, 0x80, 0x0b);
	emul_bd1688_light(s_chip, rising);
	CHECK(heart_hw_present());
	CHECK(dark());
	test_stream(1000);
	test_stream(980);
	test_stream(1020);
	test_bus();
	test_still();
	test_stop();
	test_failures_of_sensor();
	test_slow();
	test_no_movement();
	k_thread_foreach(stack_of, NULL);
#endif
	printf("%d failure(s)\n", test_failures);
	exit(test_failures ? 1 : 0);
	return 0;
}
