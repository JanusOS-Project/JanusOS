// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The accelerometer after a power-off: chips that answer only some time after their supply came
 * on, or never, on a bus as the watch's I2C2 is. Its lines are low without that supply. The
 * controller takes that for a bus in use and goes on so when they are up: until it is recovered
 * every transfer fails, however late it comes. A read that is too early for the chip takes the
 * bus as well. First the driver by itself, then the service that brings it up and tries again.
 */
#include "health/motion_hw.h"
#include "osal/zephyr.h"
#include "../common/check.h"

#include <zephyr/device.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/regulator/fake.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log_backend.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/logging/log_output.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

DEFINE_FFF_GLOBALS;

int test_failures;

/* What the driver waits, and what it may take besides on a machine that keeps up */
#define WAIT_US	  5000U
#define MARGIN_US 3000U

/* When the lines are up after the supply. A recovery before that frees nothing. */
#define LINES_US 500U

#define NEVER	  UINT32_MAX
#define WHO_AM_I  0x0f
#define CTRL1	  0x20
#define FIFO_CTRL 0x2e
#define FIFO_SRC  0x2f
#define FIFO_DATA 0x69
#define VERSION	  0x70
/* CTRL1 as the driver sets it for the stream, and to wait for a movement */
#define STREAM 0x47
#define PARKED 0x27

struct chip {
	const struct device *dev, *supply;
	uint16_t addr;
	/* When it answers, counted from its supply */
	uint32_t awake_us;
	uint8_t who, version;
	/* What a read finds that comes too early, or on a bus still taken */
	int error;
	/* How many recoveries it takes to free the bus after the supply was off */
	unsigned holds;
	bool on;
	uint32_t on_at;
	/* How long the supply was on at the first read, and the reads and switches in all */
	uint32_t first_us;
	unsigned reads, ons, offs;
};

/* When the service switched its chip's supply on, and what else it wrote there */
static uint32_t tries_ms[8];
static uint8_t regs[128];
/* Samples nobody has read yet are those since then */
static uint32_t sampled_ms;

#define CHIP(label, awake, err, held)                                  \
	{                                                              \
		.dev = DEVICE_DT_GET(DT_NODELABEL(label)),             \
		.supply = DEVICE_DT_GET(DT_NODELABEL(supply_##label)), \
		.addr = DT_REG_ADDR(DT_NODELABEL(label)),              \
		.awake_us = awake,                                     \
		.who = 0x11,                                           \
		.version = 0x28,                                       \
		.error = err,                                          \
		.holds = held,                                         \
	}

enum {
	QUICK,
	SLOW,
	LATE,
	HELD,
	DEAD,
	SERVED,
};

static struct chip chips[] = {
	[QUICK] = CHIP(quick, 0, -EIO, 1), /* at once */
	[SLOW] = CHIP(slow, 4000, -EBUSY, 1), /* within the wait */
	[LATE] = CHIP(late, 8000, -ETIMEDOUT, 1), /* within the second one */
	[HELD] = CHIP(held, 0, -EIO, 2), /* at once, on a bus that is hard to free */
	[DEAD] = CHIP(dead, NEVER, -EIO, 1),	  [SERVED] = CHIP(served, NEVER, -EIO, 1),
};

/* ---- the bus */

/* How many recoveries it takes until a transfer goes through, 0 for a free bus */
static unsigned taken;
static unsigned recoveries;
/* What a recovery gives from the one of this number on, 0 if they all go well */
static int recovery;
static unsigned recovery_from;
/* Nothing takes this bus */
static bool plain;
/* The chip whose supply was switched last: the lines are up with it */
static const struct chip *last;

static struct chip *chip_at(uint16_t addr)
{
	for (size_t i = 0; i < ARRAY_SIZE(chips); i++)
		if (chips[i].addr == addr)
			return &chips[i];
	return NULL;
}

static uint32_t age_us(const struct chip *c)
{
	return c && c->on ? k_cyc_to_us_floor32(k_cycle_get_32() - c->on_at) : 0;
}

/* What a chip that is up answers. It lies still, dial up. */
static void answer(const struct chip *c, uint8_t reg, uint8_t *to, uint32_t len)
{
	static const uint8_t flat[] = { 0, 0, 0, 0, 0x1f, 0x40 };

	switch (reg) {
	case WHO_AM_I:
		*to = c->who;
		break;
	case VERSION:
		*to = c->version;
		break;
	case FIFO_SRC:
		*to = regs[FIFO_CTRL] ?
			      MIN((k_uptime_get_32() - sampled_ms) / MOTION_SAMPLE_MS, 31) :
			      0;
		break;
	case FIFO_DATA:
		for (uint32_t i = 0; i < len; i++)
			to[i] = flat[i % sizeof(flat)];
		sampled_ms += len / sizeof(flat) * MOTION_SAMPLE_MS;
		break;
	default:
		*to = 0;
	}
}

static int bus_transfer(const struct device *dev, struct i2c_msg *msgs, uint8_t count,
			uint16_t addr)
{
	struct chip *c = chip_at(addr);
	bool read = count == 2 && msgs[0].len == 1 && (msgs[1].flags & I2C_MSG_READ);
	uint32_t age = age_us(c);
	bool early;

	ARG_UNUSED(dev);
	if (!c || !(read || (count == 1 && msgs[0].len == 2)))
		return -ENOTSUP;
	if (!c->reads++)
		c->first_us = age;
	early = !c->on || age < c->awake_us;
	if (early && !plain)
		taken = MAX(taken, 1);
	if (early || taken)
		return c->error;
	if (read) {
		answer(c, msgs[0].buf[0], msgs[1].buf, msgs[1].len);
		return 0;
	}
	regs[msgs[0].buf[0] % sizeof(regs)] = msgs[0].buf[1];
	if (msgs[0].buf[0] == FIFO_CTRL)
		sampled_ms = k_uptime_get_32();
	return 0;
}

static int bus_recover(const struct device *dev)
{
	ARG_UNUSED(dev);
	if (++recoveries >= recovery_from && recovery)
		return recovery;
	if (age_us(last) < LINES_US)
		return -ETIMEDOUT;
	if (taken)
		taken--;
	return 0;
}

static int bus_configure(const struct device *dev, uint32_t config)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(config);
	return 0;
}

static DEVICE_API(i2c, bus_api) = {
	.configure = bus_configure,
	.transfer = bus_transfer,
	.recover_bus = bus_recover,
};

DEVICE_DT_DEFINE(DT_NODELABEL(power_bus), NULL, NULL, NULL, NULL, POST_KERNEL,
		 CONFIG_I2C_INIT_PRIORITY, &bus_api);

/* ---- the supplies */

static struct chip *chip_behind(const struct device *supply)
{
	for (size_t i = 0; i < ARRAY_SIZE(chips); i++)
		if (chips[i].supply == supply)
			return &chips[i];
	return NULL;
}

static int supply_on(const struct device *dev)
{
	struct chip *c = chip_behind(dev);

	c->on = true;
	c->on_at = k_cycle_get_32();
	if (c->ons < ARRAY_SIZE(tries_ms))
		tries_ms[c->ons] = k_uptime_get_32();
	c->ons++;
	last = c;
	taken = plain ? 0 : c->holds;
	return 0;
}

static int supply_off(const struct device *dev)
{
	struct chip *c = chip_behind(dev);

	c->on = false;
	c->offs++;
	return 0;
}

/* ---- the log */

static char text[2048];
static size_t text_len;

static int text_out(uint8_t *data, size_t len, void *ctx)
{
	size_t n = MIN(len, sizeof(text) - 1 - text_len);

	ARG_UNUSED(ctx);
	memcpy(text + text_len, data, n);
	text_len += n;
	text[text_len] = '\0';
	return (int)len;
}

static uint8_t text_buf[64];
LOG_OUTPUT_DEFINE(text_output, text_out, text_buf, sizeof(text_buf));

static void text_process(const struct log_backend *backend, union log_msg_generic *msg)
{
	ARG_UNUSED(backend);
	log_output_msg_process(&text_output, &msg->log, LOG_OUTPUT_FLAG_LEVEL);
}

static void text_panic(const struct log_backend *backend)
{
	ARG_UNUSED(backend);
}

static const struct log_backend_api text_api = {
	.process = text_process,
	.panic = text_panic,
};
LOG_BACKEND_DEFINE(text_backend, text_api, true);

/* How many times the log since clear() says so */
static unsigned said(const char *what)
{
	unsigned n = 0;

	for (const char *p = text; (p = strstr(p, what)) != NULL; p += strlen(what))
		n++;
	return n;
}

static void clear(struct chip *c)
{
	c->reads = c->ons = c->offs = 0;
	c->first_us = 0;
	recoveries = 0;
	text_len = 0;
	text[0] = '\0';
}

/* ---- the driver */

/* Not read before it has had its time and the bus was freed, and never more than once more */
static int start(struct chip *c)
{
	int rc;

	clear(c);
	rc = device_init(c->dev);
	CHECK_EQ(c->ons, 1);
	CHECK(!c->reads || c->first_us >= WAIT_US);
	CHECK(recoveries >= 1 && recoveries <= 2);
	CHECK_EQ(device_is_ready(c->dev), !rc);
	/* On as long as the chip is used, off when it is given up */
	CHECK_EQ(c->on, !rc);
	CHECK_EQ(c->offs, rc ? 1 : 0);
	CHECK_EQ(regulator_is_enabled(c->supply), !rc);
	return rc;
}

/* One that answers in time is up after the wait and no later. Its first read is right: the bus was
 * freed before it, once, and there is nothing to say. */
static void test_in_time(void)
{
	static const uint8_t which[] = { QUICK, SLOW };

	for (size_t i = 0; i < ARRAY_SIZE(which); i++) {
		struct chip *c = &chips[which[i]];
		uint32_t before = k_cycle_get_32(), took;

		CHECK_EQ(start(c), 0);
		took = k_cyc_to_us_floor32(k_cycle_get_32() - before);
		CHECK(took < WAIT_US + MARGIN_US);
		CHECK_EQ(recoveries, 1);
		/* Both identity registers, each once */
		CHECK_EQ(c->reads, 2);
		CHECK_EQ(said("sc7a20h: "), 0);
	}
}

/* Too early for this one, or the bus still not free: free it again, wait and read again */
static void test_second_read(void)
{
	static const uint8_t which[] = { LATE, HELD };

	for (size_t i = 0; i < ARRAY_SIZE(which); i++) {
		struct chip *c = &chips[which[i]];

		CHECK_EQ(start(c), 0);
		CHECK_EQ(recoveries, 2);
		CHECK_EQ(c->reads, 3);
		CHECK_EQ(said("first read failed"), 1);
		CHECK_EQ(said("does not answer"), 0);
	}
}

/* One more recovery and one more read, whatever the bus says; and no read of a bus that stays
 * taken */
static void test_no_answer(void)
{
	static const int errors[] = { -EIO, -EBUSY, -ETIMEDOUT };
	struct chip *c = &chips[DEAD];

	for (size_t i = 0; i < ARRAY_SIZE(errors); i++) {
		c->error = errors[i];
		CHECK_EQ(start(c), errors[i]);
		CHECK_EQ(recoveries, 2);
		CHECK_EQ(c->reads, 2);
		CHECK_EQ(said("does not answer"), 1);
		CHECK_EQ(said("answers with ID"), 0);
	}
	c->error = -EIO;
	recovery = -ETIMEDOUT;
	for (unsigned i = 1; i <= 2; i++) {
		recovery_from = i;
		CHECK_EQ(start(c), -ETIMEDOUT);
		CHECK_EQ(recoveries, i);
		CHECK_EQ(c->reads, i - 1);
		CHECK_EQ(said("does not answer"), 1);
	}
	recovery = 0;
	/* What is not the bus's fault is not mended by freeing it */
	c->error = -ENOTSUP;
	CHECK_EQ(start(c), -ENOTSUP);
	CHECK_EQ(recoveries, 1);
	CHECK_EQ(c->reads, 1);
	c->error = -EIO;
}

/* Another chip, or another revision of this one, is told apart from none */
static void test_other_chip(void)
{
	struct chip *c = &chips[DEAD];

	c->awake_us = 0;
	c->who = 0x33;
	c->version = 0x28;
	CHECK_EQ(start(c), -ENODEV);
	CHECK_EQ(recoveries, 1);
	CHECK_EQ(said("answers with ID 33"), 1);
	CHECK_EQ(said("does not answer"), 0);
	c->who = 0x11;
	c->version = 0x26;
	CHECK_EQ(start(c), -ENODEV);
	CHECK_EQ(said("answers with ID 11, version 26"), 1);
	CHECK_EQ(said("does not answer"), 0);
}

/* A bus whose driver has no recovery does without, first and again. Last: the chip stays up */
static void test_no_recovery(void)
{
	struct chip *c = &chips[DEAD];

	c->awake_us = 8000;
	c->who = 0x11;
	c->version = 0x28;
	plain = true;
	recovery = -ENOSYS;
	recovery_from = 1;
	CHECK_EQ(start(c), 0);
	CHECK_EQ(c->reads, 3);
	plain = false;
	recovery = 0;
}

/* ---- the service */

/* The GUI's thread (main/main.c) */
#define GUI_PRIO 16

static unsigned samples, resets, resumes;

static bool receive(const struct motion_sample *s, unsigned count, uint32_t first,
		    enum motion_boundary boundary)
{
	ARG_UNUSED(first);
	CHECK_EQ(s->z, 1000);
	samples += count;
	resets += boundary == MOTION_RESET;
	resumes += boundary == MOTION_RESUME;
	return false;
}

/* The service starts with its chip as after a power-off. Gives the uptime of that. */
static uint32_t serve(struct chip *c, uint32_t awake_us)
{
	uint32_t t0;

	if (c->on)
		CHECK_EQ(regulator_disable(c->supply), 0);
	c->dev->state->initialized = false;
	clear(c);
	c->awake_us = awake_us;
	memset(regs, 0, sizeof(regs));
	samples = resets = resumes = 0;
	t0 = k_uptime_get_32();
	CHECK_EQ(motion_hw_start(receive), 0);
	return t0;
}

/* The times of the tries so far, each a little later as those before it took some time */
static void check_tries(const struct chip *c, uint32_t t0, unsigned n)
{
	static const uint32_t due_ms[] = { 0, 1000, 5000, 30000 };

	CHECK_EQ(c->ons, n);
	for (unsigned i = 0; i < MIN(n, ARRAY_SIZE(due_ms)); i++)
		CHECK(tries_ms[i] - t0 >= due_ms[i] && tries_ms[i] - t0 < due_ms[i] + 200);
}

/* Three more tries for a chip that never answers, one warning, and nothing between or after */
static void test_never(void)
{
	struct chip *c = &chips[SERVED];
	uint32_t t0;

	t0 = serve(c, NEVER);
	k_msleep(4000);
	check_tries(c, t0, 2);
	CHECK(!c->on);
	CHECK_EQ(said("accelerometer unavailable"), 0);
	k_msleep(32000);
	check_tries(c, t0, 4);
	CHECK(!c->on);
	CHECK_EQ(c->offs, 4);
	/* The driver's second read and recovery at each of them */
	CHECK_EQ(c->reads, 8);
	CHECK_EQ(recoveries, 8);
	CHECK_EQ(said("does not answer"), 4);
	CHECK_EQ(said("accelerometer unavailable"), 1);
	CHECK_EQ(samples, 0);
}

/* One that is there is up after the driver's wait. What it takes is not taken from the GUI. */
static void test_at_once(void)
{
	struct chip *c = &chips[SERVED];
	int saved = k_thread_priority_get(k_current_get());
	uint32_t t0;

	k_thread_priority_set(k_current_get(), osal_zephyr_prio(GUI_PRIO));
	t0 = serve(c, 0);
	k_busy_wait(50 * USEC_PER_MSEC);
	CHECK_EQ(c->ons, 0);
	k_thread_priority_set(k_current_get(), saved);
	k_msleep(WAIT_US / 1000 + 5);
	CHECK_EQ(regs[CTRL1], STREAM);
	k_msleep(500);
	check_tries(c, t0, 1);
	CHECK_EQ(recoveries, 1);
	CHECK_EQ(said("sc7a20h: "), 0);
	CHECK(samples > 0);
	CHECK_EQ(resets, 1);
	CHECK_EQ(said("motion: "), 0);
	/* The collector ends when it can read no more */
	taken = 1;
	k_msleep(1000);
	CHECK_EQ(said("sampling stopped"), 1);
}

/* One that comes after 2 s is found 5 s after the start, and all is as if it had been there */
static void test_after_2s(void)
{
	const struct gpio_dt_spec pin = GPIO_DT_SPEC_GET(DT_NODELABEL(served), int_gpios);
	struct chip *c = &chips[SERVED];
	int saved = k_thread_priority_get(k_current_get());
	unsigned before;
	uint32_t t0;

	CHECK_EQ(gpio_emul_input_set(pin.port, pin.pin, 1), 0);
	t0 = serve(c, NEVER);
	k_msleep(2000);
	c->awake_us = 0;
	k_msleep(2500);
	CHECK(!c->on);
	CHECK_EQ(samples, 0);
	k_msleep(1500);
	check_tries(c, t0, 3);
	CHECK(c->on);
	CHECK_EQ(c->offs, 2);
	/* The third try is like any start: the first read answers */
	CHECK_EQ(said("first read failed"), 2);
	CHECK_EQ(recoveries, 5);
	CHECK_EQ(regs[CTRL1], STREAM);
	CHECK(samples > 20);
	/* The GUI at work does not hold the samples up, as it did the tries */
	before = samples;
	k_thread_priority_set(k_current_get(), osal_zephyr_prio(GUI_PRIO));
	k_busy_wait(500 * USEC_PER_MSEC);
	CHECK(samples > before);
	k_thread_priority_set(k_current_get(), saved);
	/* It lies still: only its interrupt brings samples again, and that is armed */
	k_msleep(4500);
	CHECK_EQ(regs[CTRL1], PARKED);
	before = samples;
	k_msleep(1000);
	CHECK_EQ(samples, before);
	CHECK_EQ(resumes, 0);
	CHECK_EQ(gpio_emul_input_set(pin.port, pin.pin, 0), 0);
	k_msleep(500);
	CHECK_EQ(regs[CTRL1], STREAM);
	CHECK(samples > before);
	CHECK_EQ(resets, 1);
	CHECK_EQ(resumes, 1);
	CHECK_EQ(c->ons, 3);
	CHECK(c->on);
	CHECK_EQ(said("motion: "), 0);
}

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;

	fn();
	printf("%s: %s\n", name, test_failures == before ? "ok" : "FAILED");
}

int main(void)
{
	regulator_fake_enable_fake.custom_fake = supply_on;
	regulator_fake_disable_fake.custom_fake = supply_off;
	run("in time", test_in_time);
	run("second read", test_second_read);
	run("no answer", test_no_answer);
	run("other chip", test_other_chip);
	run("no recovery", test_no_recovery);
	run("never", test_never);
	run("at once", test_at_once);
	run("after 2 s", test_after_2s);
	printf("%d failure(s)\n", test_failures);
	exit(test_failures ? 1 : 0);
	return 0;
}
