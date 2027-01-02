// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate sensor's driver: every reading in the place of the moment its light was counted
 * at, whatever fails or comes late; and both lights off whenever nothing is measured, whatever
 * fails.
 *
 * The light the chip sees grows by one count a ms, so that each reading tells when it was taken.
 */
#include "../common/check.h"
#include "sleep.h"

#include "janus/drivers/emul_bd1688.h"
#include "janus/drivers/sensor/health.h"

#include <zephyr/device.h>
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/device.h>
#include <zephyr/pm/policy.h>

#include <limits.h>
#include <stdlib.h>

int test_failures;

#define HEART	  DT_NODELABEL(heart)
#define SLOTS	  25
#define PERIOD_MS 40
#define NONE	  JANUS_SENSOR_NO_READING
#define SLOT_DARK 6
#define SLOT_LAMP 18
/* What the chip sees: the light counts up, over what is there without it, and begins anew before
 * the chip has no more to give */
#define GREEN 10000
#define DARK  90
#define LAMP  5000
#define LONG  40000
/* From a slot's begin to the middle of the time its light is counted in; and from a start to that
 * of the first one, with the supply's 5 ms before it */
#define CENTRE_MS 17
#define BEGIN_MS  26
/* The lamp is one conversion's, 40 ms, or what the driver's timer leaves it */
#define LAMP_MAX_MS 43

static const struct device *const heart = DEVICE_DT_GET(HEART);
static const struct emul *const chip = EMUL_DT_GET(HEART);
static const struct device *const supply = DEVICE_DT_GET(DT_NODELABEL(supply));
static const struct gpio_dt_spec lamp = GPIO_DT_SPEC_GET(HEART, lamp_gpios);
static const struct sensor_trigger trigger = { SENSOR_TRIG_FIFO_WATERMARK, SENSOR_CHAN_GREEN };

struct second {
	int rc;
	int64_t at;
	int light[SLOTS];
	int dark, lamp, worn;
};

K_MSGQ_DEFINE(s_seconds, sizeof(struct second), 12, 8);

/* --- the lamp: each time its pin is set ------------------------------------------------------- */

static struct gpio_callback s_wire;
static int64_t s_lamp_since;
static unsigned s_lamp_longest, s_lamp_times, s_lamp_unguarded;

static bool lamp_lit(void)
{
	return gpio_emul_output_get(lamp.port, lamp.pin) != 0;
}

static void lamp_set(const struct device *port, struct gpio_callback *wire, gpio_port_pins_t pins)
{
	ARG_UNUSED(port);
	ARG_UNUSED(wire);
	ARG_UNUSED(pins);
	if (lamp_lit() && !s_lamp_since) {
		s_lamp_since = k_uptime_get();
		s_lamp_times++;
		/* No sleep that isolates the pads while a pin is to stay up */
		if (!pm_policy_state_lock_is_active(PM_STATE_SUSPEND_TO_IDLE, 0))
			s_lamp_unguarded++;
	} else if (!lamp_lit() && s_lamp_since) {
		s_lamp_longest = MAX(s_lamp_longest, (unsigned)(k_uptime_get() - s_lamp_since));
		s_lamp_since = 0;
	}
}

/* --- the sensor ------------------------------------------------------------------------------- */

static void rising(int64_t us, uint32_t *green, uint32_t *lamp_light, uint32_t *dark)
{
	*green = GREEN + us / 1000 % LONG;
	*lamp_light = LAMP;
	*dark = DARK;
}

static int get(enum sensor_channel chan)
{
	struct sensor_value v;
	int rc = sensor_channel_get(heart, chan, &v);

	return rc ? rc : v.val1;
}

static void handed_over(const struct device *dev, const struct sensor_trigger *trig)
{
	struct second s = { 0 };
	struct sensor_value at;

	ARG_UNUSED(trig);
	s.rc = sensor_sample_fetch(dev);
	if (!s.rc) {
		for (unsigned i = 0; i < SLOTS; i++)
			s.light[i] = get(SENSOR_CHAN_GREEN);
		/* A 26th there is not */
		CHECK_EQ(get(SENSOR_CHAN_GREEN), -ENODATA);
		s.dark = get(SENSOR_CHAN_AMBIENT_LIGHT);
		s.lamp = get((enum sensor_channel)JANUS_SENSOR_CHAN_SECOND_LAMP);
		s.worn = get(SENSOR_CHAN_PROX);
		CHECK_EQ(sensor_channel_get(dev, (enum sensor_channel)JANUS_SENSOR_CHAN_UPTIME,
					    &at),
			 0);
		s.at = (int64_t)at.val1 * 1000 + at.val2 / 1000;
		CHECK_EQ(sensor_sample_fetch(dev), -EAGAIN);
	}
	CHECK_EQ(k_msgq_put(&s_seconds, &s, K_NO_WAIT), 0);
}

static int rate(int hz)
{
	struct sensor_value v = { .val1 = hz };

	return sensor_attr_set(heart, SENSOR_CHAN_GREEN, SENSOR_ATTR_SAMPLING_FREQUENCY, &v);
}

static uint8_t reg(uint8_t r)
{
	return emul_bd1688_get(chip, r);
}

/* Off, all of it: the chip, its light, the lamp, the supply */
static bool all_dark(void)
{
	return !lamp_lit() && !reg(0x80) && !reg(0x83) && !regulator_is_enabled(supply) &&
	       !pm_policy_state_lock_is_active(PM_STATE_SUSPEND_TO_IDLE, 0);
}

/* What lives on from the last case ends, and what it counted */
static void clean(void)
{
	emul_bd1688_fail(chip, 0, 0, EMUL_BD1688_LOST, 0);
	emul_bd1688_speed(chip, 1000);
	CHECK_EQ(rate(0), 0);
	CHECK(all_dark());
	k_msleep(2);
	k_msgq_purge(&s_seconds);
	emul_bd1688_reset_counts(chip);
	s_lamp_longest = s_lamp_times = 0;
}

/* The next second, which has to come within this time */
static struct second next(int ms)
{
	struct second s = { .rc = -ETIMEDOUT };

	(void)k_msgq_get(&s_seconds, &s, K_MSEC(ms));
	return s;
}

/* How many ms after the moment that its place stands for the light of a reading was counted */
static int off(const struct second *s, unsigned i)
{
	int want = (s->at + i * PERIOD_MS) % LONG;

	return (s->light[i] - GREEN - DARK - want + LONG + LONG / 2) % LONG - LONG / 2;
}

/* How many of its readings are missing, but for the two that always are; each other one of the
 * moment its place stands for. by is what it may be off by, in ms */
static unsigned missing(const struct second *s, int by)
{
	unsigned n = 0;

	for (unsigned i = 0; i < SLOTS; i++) {
		if (i == SLOT_DARK || i == SLOT_LAMP) {
			CHECK_EQ(s->light[i], NONE);
		} else if (s->light[i] == NONE) {
			n++;
		} else if (abs(off(s, i)) > by) {
			printf("reading %u is %d ms off\n", i, off(s, i));
			CHECK(false);
		}
	}
	if (s->dark == NONE)
		n++;
	else
		/* Not a count of the light before it or after it */
		CHECK_EQ(s->dark, DARK);
	if (s->lamp == NONE)
		n++;
	else
		CHECK_EQ(s->lamp, DARK + LAMP);
	return n;
}

/* Nothing of a lower priority runs for ms. Halted, not in a loop: QEMU would take a second of its
 * own for every 30 ms of that */
static void hold_processor(unsigned ms)
{
	static struct k_timer timer;
	unsigned key;

	if (!ms)
		return;
	k_timer_init(&timer, NULL, NULL);
	k_timer_start(&timer, K_TIMEOUT_ABS_MS(k_uptime_get() + ms), K_NO_WAIT);
	for (;;) {
		key = irq_lock();
		if (k_timer_status_get(&timer))
			break;
		k_cpu_atomic_idle(key);
	}
	irq_unlock(key);
}

/* --- the cases -------------------------------------------------------------------------------- */

/* Another chip at the address: it takes what is written, and reads ff */
static int answers_ff(const struct emul *target, struct i2c_msg *msgs, int num, int addr)
{
	ARG_UNUSED(target);
	ARG_UNUSED(addr);
	for (int i = 0; i < num; i++)
		if (msgs[i].flags & I2C_MSG_READ)
			memset(msgs[i].buf, 0xff, msgs[i].len);
	return 0;
}

static void test_probe(void)
{
	const struct device *absent = DEVICE_DT_GET(DT_NODELABEL(absent));
	const struct device *other = DEVICE_DT_GET(DT_NODELABEL(other));
	const struct emul *other_chip = EMUL_DT_GET(DT_NODELABEL(other));
	static struct i2c_emul_api ff = { .transfer = answers_ff };
	struct sensor_value v = { .val1 = 25 };

	emul_bd1688_fail(EMUL_DT_GET(DT_NODELABEL(absent)), 0, UINT_MAX, EMUL_BD1688_LOST, 0);
	other_chip->bus.i2c->mock_api = &ff;
	CHECK_EQ(device_init(absent), -ENODEV);
	CHECK(!device_is_ready(absent));
	CHECK_EQ(device_init(other), -ENODEV);
	CHECK(!device_is_ready(other));
	CHECK(!regulator_is_enabled(supply));

	/* Left lit by a program that ended in the middle; and the first transfer fails */
	emul_bd1688_set(chip, 0x83, 0x0f);
	emul_bd1688_set(chip, 0x80, 0x0b);
	CHECK(emul_bd1688_lit(chip));
	emul_bd1688_fail(chip, 0, 1, EMUL_BD1688_LOST, 0);
	CHECK_EQ(device_init(heart), 0);
	CHECK(device_is_ready(heart));
	CHECK(all_dark());

	CHECK_EQ(sensor_sample_fetch(heart), -EAGAIN);
	CHECK_EQ(get(SENSOR_CHAN_GREEN), -ENODATA);
	CHECK_EQ(sensor_trigger_set(heart, &trigger, handed_over), 0);
	CHECK_EQ(rate(50), -EINVAL);
	CHECK_EQ(sensor_attr_set(heart, SENSOR_CHAN_HUMIDITY, SENSOR_ATTR_SAMPLING_FREQUENCY, &v),
		 -ENOTSUP);
}

static void test_seconds(void)
{
	int64_t began = k_uptime_get(), at = 0;
	struct emul_bd1688_counts counts;

	CHECK_EQ(rate(25), 0);
	CHECK(regulator_is_enabled(supply));
	for (unsigned i = 0; i < 5; i++) {
		struct second s = next(i ? 1001 : 1010);

		CHECK_EQ(s.rc, 0);
		CHECK_EQ(missing(&s, 1), 0);
		CHECK_EQ(s.worn, 1);
		if (i)
			CHECK_EQ(s.at, at + 1000);
		else
			CHECK(s.at - began >= CENTRE_MS && s.at - began <= BEGIN_MS);
		at = s.at;
	}
	/* The lamp is lit once a second, for one conversion */
	CHECK(s_lamp_longest == 39 || s_lamp_longest == 40);
	CHECK_EQ(s_lamp_times, 5);
	counts = emul_bd1688_counts(chip);
	CHECK_EQ(counts.highest_drive, 0x0f);
	/* Each begun by the driver, the next one never there before its result was taken */
	CHECK(counts.begun >= 5 * SLOTS);
	CHECK_EQ(counts.free_running, 0);
	CHECK_EQ(reg(0x81), 0xc7);
	CHECK_EQ(reg(0x82), 0x08);
	CHECK_EQ(reg(0x85), 0xfe);
	clean();
}

static uint32_t s_worn[3];

static void fixed(int64_t us, uint32_t *green, uint32_t *lamp_light, uint32_t *dark)
{
	ARG_UNUSED(us);
	*green = s_worn[0];
	*lamp_light = s_worn[1];
	*dark = s_worn[2];
}

/* A light that does not change gives the same count in all readings, also in those after the two of
 * each second in which it is off and cools */
static void test_even(void)
{
	static const uint32_t greens[] = { 2920, 6150, 24600, 50000 };

	emul_bd1688_light(chip, fixed);
	s_worn[1] = 5000;
	s_worn[2] = 0;
	CHECK_EQ(rate(25), 0);
	for (unsigned n = 0; n < ARRAY_SIZE(greens); n++) {
		struct second s;

		s_worn[0] = greens[n];
		/* The one that it changed in */
		(void)next(1100);
		s = next(1100);
		CHECK_EQ(s.rc, 0);
		for (unsigned i = 0; i < SLOTS; i++) {
			if (i != SLOT_DARK && i != SLOT_LAMP)
				CHECK(abs(s.light[i] - (int)greens[n]) <= 1);
		}
	}
	emul_bd1688_light(chip, rising);
	clean();
}

/* On skin: each of the four conditions by itself */
static void test_worn(void)
{
	static const struct {
		uint32_t light[3];
		bool worn;
	} cases[] = {
		{ { 20000, 5000, 90 }, true },
		{ { 1000, 300, 0 }, true },
		{ { 999, 5000, 90 }, false },
		{ { 20000, 299, 0 }, false },
		{ { 7000, 5000, 46000 }, true },
		{ { 7001, 5000, 46000 }, false },
		{ { 2000, 1000, 45000 }, true },
		{ { 2000, 1000, 45001 }, false },
		/* Of an HK10 ULTRA3: on a table, and the least on an arm */
		{ { 2931, 70, 0 }, false },
		{ { 5430, 540, 0 }, true },
	};

	emul_bd1688_light(chip, fixed);
	memcpy(s_worn, cases[0].light, sizeof(s_worn));
	CHECK_EQ(rate(25), 0);
	for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
		struct second s;

		memcpy(s_worn, cases[i].light, sizeof(s_worn));
		/* The one that it changed in */
		(void)next(1100);
		s = next(1100);
		CHECK_EQ(s.rc, 0);
		/* The dark limit of 45000 is below what 7000 more would need for the other one */
		CHECK_EQ(s.worn, cases[i].worn && cases[i].light[2] <= 45000);
	}
	emul_bd1688_light(chip, rising);
	clean();
}

/*
 * Transfer n of a start, the second after it and the stop fails, and no other. Nothing but the
 * readings next to it may be lost, and it ends in the dark.
 */
static void one_failure(unsigned n, enum emul_bd1688_fault fault, unsigned busy_ms)
{
	unsigned apart = 0;
	struct second s;
	int rc;

	emul_bd1688_fail(chip, n, 1, fault, busy_ms);
	rc = rate(25);
	CHECK_EQ(rc, 0);
	s = next(1300);
	CHECK_EQ(s.rc, 0);
	/* Of a light that did or did not come on with the transfer that failed nobody knows how
	 * long it was on. Three readings may be as far off as that is, half as far as the next one */
	CHECK(missing(&s, 25) <= (busy_ms ? 3 : 2));
	for (unsigned i = 0; i < SLOTS; i++)
		apart += s.light[i] != NONE && abs(off(&s, i)) > 4;
	CHECK(apart <= 3);
	/* Where the dark reading or the lamp's is missing nobody can tell yet */
	if (s.dark != NONE && s.lamp != NONE)
		CHECK_EQ(s.worn, 1);
	/* Of the beginning of the next one, and then the failure at the latest in the stop */
	k_msleep(5);
	CHECK_EQ(rate(0), 0);
	CHECK(all_dark());
	CHECK(s_lamp_longest <= LAMP_MAX_MS);
	CHECK(emul_bd1688_counts(chip).highest_drive <= 0x0f);
	clean();
}

static unsigned transfers_of_a_second(void)
{
	unsigned n;

	CHECK_EQ(rate(25), 0);
	(void)next(1100);
	k_msleep(5);
	CHECK_EQ(rate(0), 0);
	n = emul_bd1688_counts(chip).transfers;
	clean();
	return n;
}

static void test_one_failure(void)
{
	unsigned all = transfers_of_a_second();

	CHECK(all > 80 && all < 100);
	for (unsigned n = 0; n < all; n++) {
		one_failure(n, EMUL_BD1688_LOST, 0);
		one_failure(n, EMUL_BD1688_TAKEN, 0);
	}
	/* As the watch's bus, which holds the processor for it */
	for (unsigned n = 0; n < all; n += 3)
		one_failure(n, EMUL_BD1688_TAKEN, 30);
	printf("one failure: %u transfers, %u runs\n", all, 2 * all + DIV_ROUND_UP(all, 3));
}

/* From transfer n on every one fails: that is told, and no light is on that can be put out */
static void test_failure_for_good(void)
{
	unsigned all = transfers_of_a_second(), told = 0;

	for (unsigned n = 0; n < all - 2; n++) {
		struct second s = { 0 };
		int rc;

		emul_bd1688_fail(chip, n, UINT_MAX, EMUL_BD1688_LOST, 0);
		rc = rate(25);
		while (!rc && !s.rc)
			s = next(1300);
		CHECK_EQ(rc ? rc : s.rc, -EIO);
		told += rc != 0;
		CHECK(!lamp_lit());
		CHECK(!pm_policy_state_lock_is_active(PM_STATE_SUSPEND_TO_IDLE, 0));
		CHECK(s_lamp_longest <= LAMP_MAX_MS);
		CHECK_EQ(sensor_sample_fetch(heart), -EAGAIN);
		/* The chip did not hear it. It is told once the bus is back, by nobody else */
		emul_bd1688_fail(chip, 0, 0, EMUL_BD1688_LOST, 0);
		k_msleep(1010);
		CHECK(all_dark());
		clean();
	}
	CHECK(told > 0 && told < all / 2);
	printf("failures for good: %u runs, %u of them in the start\n", all - 2, told);

	/* A bus that never comes back is left alone in the end, and takes a new start */
	CHECK_EQ(rate(25), 0);
	emul_bd1688_fail(chip, 0, UINT_MAX, EMUL_BD1688_LOST, 0);
	CHECK_EQ(next(1300).rc, -EIO);
	k_msleep(40000);
	emul_bd1688_reset_counts(chip);
	k_msleep(100000);
	CHECK_EQ(emul_bd1688_counts(chip).transfers, 0);
	CHECK(!regulator_is_enabled(supply));
	emul_bd1688_fail(chip, 0, 0, EMUL_BD1688_LOST, 0);
	CHECK_EQ(rate(25), 0);
	CHECK_EQ(next(1100).rc, 0);
	/* One that is to be told again, and begun anew before that */
	emul_bd1688_fail(chip, 0, UINT_MAX, EMUL_BD1688_LOST, 0);
	CHECK_EQ(next(1300).rc, -EIO);
	emul_bd1688_fail(chip, 0, 0, EMUL_BD1688_LOST, 0);
	CHECK_EQ(rate(25), 0);
	for (unsigned i = 0; i < 3; i++) {
		struct second s = next(1100);

		CHECK_EQ(s.rc, 0);
		CHECK_EQ(missing(&s, 1), 0);
	}
	clean();
}

/* Something of a higher priority takes the processor for ms, from a moment in slot on */
static void held_up(unsigned slot, unsigned ms, unsigned lost)
{
	int64_t began, at = 0;
	unsigned n = 0;

	CHECK_EQ(rate(25), 0);
	began = k_uptime_get() + 2;
	k_sleep(K_TIMEOUT_ABS_MS(began + slot * PERIOD_MS + 38));
	hold_processor(ms);
	for (unsigned i = 0; i < 2; i++) {
		struct second s = next(1100);

		CHECK_EQ(s.rc, 0);
		n += missing(&s, 4);
		if (i)
			CHECK_EQ((s.at - at) % 1000, 0);
		at = s.at;
	}
	if (n > lost) {
		printf("held up for %u ms in slot %u: %u lost\n", ms, slot, n);
		CHECK(false);
	}
	if (ms > 8)
		CHECK(n > 0);
	CHECK(s_lamp_longest <= LAMP_MAX_MS);
	clean();
}

static void test_late(void)
{
	static const struct {
		unsigned ms, lost;
	} cases[] = {
		/* 2 ms of it are left of the slot. Up to 3 the next one is begun late */
		{ 3, 0 },
		{ 5, 0 },
		{ 8, 1 },
		{ 18, 1 },
		{ 30, 2 },
		{ 60, 3 },
		{ 90, 4 },
		{ 250, 8 },
		/* Free again just as a later slot begins, which is not the next one */
		{ 42, 2 },
		{ 83, 3 },
	};

	for (unsigned slot = 0; slot < SLOTS; slot++)
		for (unsigned i = 0; i < ARRAY_SIZE(cases); i++)
			held_up(slot, cases[i].ms, cases[i].lost);
	/* Through whole seconds: those are not given, and the time of the next one tells it */
	for (unsigned slot = 0; slot < SLOTS; slot += 6)
		held_up(slot, 2300, 2 * SLOTS);
}

/* A reading every 40 ms from a clock that is late by another ms each time */
static void test_jitter(void)
{
	unsigned lost = 0;

	CHECK_EQ(rate(25), 0);
	for (unsigned i = 0; i < 200; i++) {
		k_msleep(7);
		hold_processor(i * 37 % 4);
	}
	for (unsigned i = 0; i < 3; i++) {
		struct second s = next(1100);

		CHECK_EQ(s.rc, 0);
		lost += missing(&s, 4);
	}
	CHECK_EQ(lost, 0);
	clean();
}

/*
 * Transfers that take as long as the watch's, and longer: no reading is lost, and none later than
 * the one before. What a slot is late by must not go over into the next one.
 */
static void test_bus(void)
{
	static const struct {
		unsigned us, permille;
	} cases[] = { { 350, 1000 }, { 350, 1100 }, { 600, 1000 } };
	/* And three behind each that are readings */
	static const unsigned held[] = { 1, 8, 14, 20 };
	struct second s;

	for (unsigned c = 0; c < ARRAY_SIZE(cases); c++) {
		unsigned lost = 0;
		int latest = 0;

		emul_bd1688_takes(chip, cases[c].us);
		emul_bd1688_speed(chip, cases[c].permille);
		CHECK_EQ(rate(25), 0);
		for (unsigned n = 0; n < 12; n++) {
			s = next(1100);
			CHECK_EQ(s.rc, 0);
			lost += missing(&s, 4);
			for (unsigned i = 0; i < SLOTS; i++)
				if (s.light[i] != NONE)
					latest = MAX(latest, off(&s, i));
		}
		printf("transfers of %u us and their bytes, %u permille: %u lost, %d ms late\n",
		       cases[c].us, cases[c].permille, lost, latest);
		CHECK_EQ(lost, 0);
		clean();
	}

	/* One that something else made late is as soon as the others were within three slots */
	emul_bd1688_takes(chip, 350);
	CHECK_EQ(rate(25), 0);
	s = next(1100);
	for (unsigned h = 0; h < ARRAY_SIZE(held); h++) {
		int usual = off(&s, held[h]);

		k_sleep(K_TIMEOUT_ABS_MS(s.at - CENTRE_MS + 2000 + held[h] * PERIOD_MS - 1));
		k_msgq_purge(&s_seconds);
		hold_processor(4);
		s = next(1100);
		CHECK_EQ(s.rc, 0);
		CHECK_EQ(missing(&s, 6), 0);
		printf("slot %u %d ms late, the next ones %d, %d and %d; %d without that\n",
		       held[h], off(&s, held[h]), off(&s, held[h] + 1), off(&s, held[h] + 2),
		       off(&s, held[h] + 3), usual);
		CHECK(off(&s, held[h]) >= usual + 2);
		for (unsigned i = held[h] + 3; i < SLOTS; i++)
			CHECK(s.light[i] == NONE || off(&s, i) <= usual + 1);
		s = next(1100);
		CHECK_EQ(missing(&s, 3), 0);
	}
	clean();
	emul_bd1688_takes(chip, 0);
}

static void test_stop(void)
{
	static const unsigned into[] = { 0, 1, 20, 39 };

	for (unsigned slot = 0; slot <= SLOTS; slot++) {
		for (unsigned i = 0; i < ARRAY_SIZE(into); i++) {
			int64_t began;

			CHECK_EQ(rate(25), 0);
			began = k_uptime_get() + 2;
			k_sleep(K_TIMEOUT_ABS_MS(began + slot * PERIOD_MS + into[i]));
			CHECK_EQ(rate(0), 0);
			CHECK(all_dark());
			k_msgq_purge(&s_seconds);
			/* And nothing comes after it */
			emul_bd1688_reset_counts(chip);
			CHECK_EQ(next(100).rc, -ETIMEDOUT);
			CHECK_EQ(emul_bd1688_counts(chip).transfers, 0);
			CHECK(all_dark());
			clean();
		}
	}
	/* Again and again, without and with a second in between, and each asked for twice */
	for (unsigned i = 0; i < 5; i++) {
		struct second s;

		CHECK_EQ(rate(25), 0);
		CHECK_EQ(rate(0), 0);
		CHECK_EQ(rate(0), 0);
		CHECK(all_dark());
		CHECK_EQ(rate(25), 0);
		CHECK_EQ(rate(25), 0);
		s = next(1100);
		CHECK_EQ(s.rc, 0);
		CHECK_EQ(missing(&s, 1), 0);
		CHECK_EQ(s.worn, 1);
		clean();
	}
}

static void test_suspend(void)
{
	static const unsigned at[] = { 1, SLOT_DARK, SLOT_LAMP, SLOT_LAMP + 1 };
	struct second s;

	for (unsigned i = 0; i < ARRAY_SIZE(at); i++) {
		CHECK_EQ(rate(25), 0);
		k_msleep(at[i] * PERIOD_MS + 20);
		CHECK_EQ(lamp_lit(), at[i] == SLOT_LAMP);
		CHECK_EQ(pm_device_action_run(heart, PM_DEVICE_ACTION_SUSPEND), 0);
		CHECK(all_dark());
		CHECK_EQ(rate(25), -EACCES);
		CHECK(all_dark());
		CHECK_EQ(next(1100).rc, -ETIMEDOUT);
		CHECK_EQ(pm_device_action_run(heart, PM_DEVICE_ACTION_RESUME), 0);
		/* It does not go on by itself */
		CHECK_EQ(next(1100).rc, -ETIMEDOUT);
		CHECK_EQ(rate(25), 0);
		s = next(1100);
		CHECK_EQ(s.rc, 0);
		CHECK_EQ(missing(&s, 1), 0);
		clean();
	}
	/* The chip does not hear it: not asleep then, and it is told again */
	CHECK_EQ(rate(25), 0);
	k_msleep(SLOT_LAMP * PERIOD_MS + 20);
	emul_bd1688_fail(chip, 0, UINT_MAX, EMUL_BD1688_LOST, 0);
	CHECK_EQ(pm_device_action_run(heart, PM_DEVICE_ACTION_SUSPEND), -EIO);
	CHECK(!lamp_lit());
	emul_bd1688_fail(chip, 0, 0, EMUL_BD1688_LOST, 0);
	k_msleep(1010);
	CHECK(all_dark());
	CHECK_EQ(pm_device_action_run(heart, PM_DEVICE_ACTION_SUSPEND), 0);
	CHECK_EQ(pm_device_action_run(heart, PM_DEVICE_ACTION_RESUME), 0);
	clean();
}

/* No two of them have quite the same clock. One that needs more than the 40 ms gives its results
 * too late, which are not taken for what was before them */
static void test_clock(void)
{
	for (unsigned permille = 940; permille <= 1250; permille += 10) {
		unsigned lost = 0;

		emul_bd1688_speed(chip, permille);
		CHECK_EQ(rate(25), 0);
		for (unsigned i = 0; i < 3; i++) {
			struct second s = next(1100);

			CHECK_EQ(s.rc, 0);
			lost += missing(&s, 4);
			CHECK_EQ(s.worn, 1);
		}
		CHECK_EQ(lost, 0);
		clean();
	}
	emul_bd1688_speed(chip, 1300);
	CHECK_EQ(rate(25), 0);
	CHECK_EQ(next(1100).rc, -ETIME);
	CHECK(all_dark());
	clean();
}

/* What the thread has of its stack left at the lowest */
static void stack_of(const struct k_thread *thread, void *left)
{
	size_t n;

	if (!strcmp(k_thread_name_get((k_tid_t)thread), "heart_light") &&
	    !k_thread_stack_space_get(thread, &n))
		*(size_t *)left = n;
}

/* How often the processor is woken in so many ms while this thread sleeps */
static unsigned wakeups(int ms)
{
	k_msleep(100);
	emul_bd1688_reset_counts(chip);
	sleeps = 0;
	k_msleep(ms);
	return sleeps;
}

static void test_cost(void)
{
	/* This thread's own, and the kernel's for its clock, before anything was ever measured */
	static unsigned nothing;
	struct emul_bd1688_counts counts;
	size_t left = 0;
	unsigned woken;

	if (!nothing) {
		nothing = wakeups(100000);
		return;
	}
	CHECK_EQ(rate(25), 0);
	woken = wakeups(10000);
	counts = emul_bd1688_counts(chip);
	CHECK_EQ(rate(0), 0);
	printf("measuring for 10 s: %u transfers, %u bytes, %u wake-ups\n", counts.transfers,
	       counts.bytes, woken);
	/* A read and two writes each, and the light changed four times a second; a wake-up each,
	 * and the kernel's */
	CHECK_EQ(counts.transfers, 10 * (25 * 3 + 4));
	CHECK(woken >= 250 && woken <= 250 + nothing / 10 + 1);

	woken = wakeups(100000);
	printf("stopped for 100 s: %u transfers, %u wake-ups, %u before the first time\n",
	       emul_bd1688_counts(chip).transfers, woken, nothing);
	CHECK_EQ(emul_bd1688_counts(chip).transfers, 0);
	CHECK(woken <= nothing);

	k_thread_foreach(stack_of, &left);
	printf("stack: %zu of %u bytes used\n", CONFIG_SENSOR_BD1688_STACK_SIZE - left,
	       CONFIG_SENSOR_BD1688_STACK_SIZE);
	CHECK(left >= CONFIG_SENSOR_BD1688_STACK_SIZE / 2);
	clean();
}

int main(void)
{
	static const struct {
		const char *name;
		void (*run)(void);
	} cases[] = {
		{ "nothing", test_cost },
		{ "probe", test_probe },
		{ "seconds", test_seconds },
		{ "even", test_even },
		{ "worn", test_worn },
		{ "one failure", test_one_failure },
		{ "failure for good", test_failure_for_good },
		{ "late", test_late },
		{ "jitter", test_jitter },
		{ "bus", test_bus },
		{ "stop", test_stop },
		{ "suspend", test_suspend },
		{ "clock", test_clock },
		{ "cost", test_cost },
	};

	emul_bd1688_light(chip, rising);
	gpio_init_callback(&s_wire, lamp_set, BIT(lamp.pin));
	CHECK_EQ(gpio_add_callback(lamp.port, &s_wire), 0);
	for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
		int before = test_failures;

		cases[i].run();
		if (test_failures == before)
			printf("%s: ok\n", cases[i].name);
		else
			printf("%s: FAILED\n", cases[i].name);
	}
	CHECK_EQ(s_lamp_unguarded, 0);
	printf("%d failure(s)\n", test_failures);
	exit(test_failures ? 1 : 0);
}
