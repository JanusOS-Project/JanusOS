// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * An emulated SC7A20H, see accel.h: as much of it as drivers/sensor/sc7a20h.c uses.
 */
#include "accel.h"

#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>

#define ACCEL	   DT_ALIAS(accel0)
#define FIFO_SIZE  32
#define CTRL1	   0x20
#define CTRL3	   0x22
#define FIFO_CTRL  0x2e
#define FIFO_SRC   0x2f
#define FIFO_DATA  0x69
#define RATE_50_HZ 0x47
#define ON_MOTION  BIT(5)

static const struct gpio_dt_spec s_pin = GPIO_DT_SPEC_GET(ACCEL, int_gpios);

static void sample(struct k_timer *timer);
static K_TIMER_DEFINE(s_clock, sample, NULL);

static uint8_t s_regs[128] = { [0x0f] = 0x11, [0x70] = 0x28 };
static bool s_still, s_gone;
static unsigned s_transfers, s_takes_us;
static uint32_t s_period_us = MOTION_SAMPLE_MS * 1000;
static int64_t s_next_us;
/* When each was taken, in ms; -1 for one that is still */
static int32_t s_fifo[FIFO_SIZE];
static unsigned s_first, s_count;
static bool s_over;

/* The chip's pin, low while there is something: with the interrupts locked */
static void interrupt(void)
{
	bool on;

	if (s_regs[CTRL3] & ON_MOTION)
		on = !s_still;
	else
		on = s_regs[FIFO_CTRL] && s_count > (s_regs[FIFO_CTRL] & 0x1f);
	(void)gpio_emul_input_set(s_pin.port, s_pin.pin, !on);
}

static void sample(struct k_timer *timer)
{
	s_next_us += s_period_us;
	k_timer_start(timer, K_TIMEOUT_ABS_MS(s_next_us / 1000), K_NO_WAIT);
	if (s_regs[CTRL1] != RATE_50_HZ || !s_regs[FIFO_CTRL])
		return;
	if (s_count == FIFO_SIZE) {
		s_over = true;
		return;
	}
	s_fifo[(s_first + s_count++) % FIFO_SIZE] = s_still ? -1 : k_uptime_get() & 0xffffff;
	interrupt();
}

static int32_t twelve(uint32_t bits)
{
	return sign_extend(bits & 0xfff, 11);
}

static void write_reg(uint8_t reg, uint8_t val)
{
	s_regs[reg] = val;
	if (reg == FIFO_CTRL && !val) {
		s_count = 0;
		s_over = false;
	}
	if (reg == CTRL1 && val && !s_next_us) {
		s_next_us = k_uptime_get() * 1000 + s_period_us;
		k_timer_start(&s_clock, K_TIMEOUT_ABS_MS(s_next_us / 1000), K_NO_WAIT);
	}
	interrupt();
}

static void read_regs(uint8_t reg, uint8_t *buf, uint32_t len)
{
	if (reg != FIFO_DATA) {
		buf[0] = reg == FIFO_SRC ? (s_over ? BIT(6) : 0) | MIN(s_count, 31) : s_regs[reg];
		return;
	}
	for (uint32_t i = 0; i + 6 <= len && s_count; i += 6) {
		int32_t ms = s_fifo[s_first];

		/* 12 bits an axis, in the upper ones of 16 */
		sys_put_be16(ms < 0 ? 0 : twelve(ms) * 16, buf + i);
		sys_put_be16(ms < 0 ? 0 : twelve(ms >> 12) * 16, buf + i + 2);
		sys_put_be16(500 * 16, buf + i + 4);
		s_first = (s_first + 1) % FIFO_SIZE;
		s_count--;
	}
	interrupt();
}

static int transfer(const struct emul *target, struct i2c_msg *msgs, int count, int addr)
{
	unsigned key, bytes = 0;
	int rc = 0;

	ARG_UNUSED(target);
	ARG_UNUSED(addr);
	for (int i = 0; i < count; i++)
		bytes += 1 + msgs[i].len;
	if (s_takes_us) {
		k_sched_lock();
		k_busy_wait(s_takes_us + bytes * 225 / 10);
		k_sched_unlock();
	}
	key = irq_lock();
	s_transfers++;
	if (s_gone)
		rc = -EIO;
	else if (count == 1 && msgs[0].len == 2)
		write_reg(msgs[0].buf[0], msgs[0].buf[1]);
	else if (count == 2 && (msgs[1].flags & I2C_MSG_READ))
		read_regs(msgs[0].buf[0], msgs[1].buf, msgs[1].len);
	else
		rc = -EINVAL;
	irq_unlock(key);
	return rc;
}

static const struct i2c_emul_api s_bus = { .transfer = transfer };

static int init(const struct emul *target, const struct device *parent)
{
	ARG_UNUSED(target);
	ARG_UNUSED(parent);
	return 0;
}

EMUL_DT_DEFINE(ACCEL, init, NULL, NULL, &s_bus, NULL);

uint32_t accel_taken(const struct motion_sample *s)
{
	return (uint32_t)(s->x / 2 & 0xfff) | (uint32_t)(s->y / 2 & 0xfff) << 12;
}

void accel_speed(unsigned permille)
{
	s_period_us = MOTION_SAMPLE_MS * permille;
}

void accel_still(bool on)
{
	unsigned key = irq_lock();

	s_still = on;
	interrupt();
	irq_unlock(key);
}

void accel_takes(unsigned us)
{
	s_takes_us = us;
}

void accel_gone(void)
{
	s_gone = true;
}

bool accel_waits(void)
{
	return (s_regs[CTRL3] & ON_MOTION) != 0;
}

unsigned accel_batch(void)
{
	return (s_regs[FIFO_CTRL] & 0x1f) + 1;
}

unsigned accel_transfers(void)
{
	return s_transfers;
}
