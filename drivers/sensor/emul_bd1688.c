// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A BD1688 on Zephyr's emulated I2C bus that does what was measured on a watch's:
 *
 * - With bits 0 and 1 of the control register it converts on and on, each result over the last one.
 *   Bit 0 cleared stops it, where the last result stays. Set again it begins anew and clears the
 *   ready bit, which a read does not.
 * - A conversion is 2 ms, the cycles of waiting, and those in which light is counted, of 0.496 ms
 *   each.
 * - The counts go with the cycles, the gain and the current. Each light is counted for as long as
 *   it is on while the chip counts, and no longer: a lamp switched at the wrong moment shows.
 * - Its own light is stronger after a conversion without it, and less so with each one that follows.
 *
 * Time is the processor's cycle counter, looked at with each transfer and each time the lamp's pin
 * is set. It has no timer, and never wakes the processor.
 */
#define DT_DRV_COMPAT hk_bd1688

#include "janus/drivers/emul_bd1688.h"

#include "bd1688_chip.h"

#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/sys/byteorder.h>

#include <string.h>

/* The registers, numbered from 0x80 */
#define FIRST	 0x80
#define REGS	 0x20
#define AT(reg)	 ((reg) - FIRST)
#define WARM_US	 2000
#define CYCLE_US 496
/* A byte and its acknowledgement on a bus at 400 kHz, in tenths of a us */
#define BYTE_US_10 225
/* What the counts are relative to */
#define CYCLES_FULL 57
#define DRIVE_FULL  15
#define GAIN_FULL   32

struct bd1688_emul_data {
	struct k_spinlock lock;
	const struct emul *target;
	/* Tells of the lamp's pin, and whether it is lit */
	struct gpio_callback wire;
	bool lamp;
	uint8_t regs[REGS];
	emul_bd1688_light_t light;
	unsigned permille;
	/* When the emulation was last brought up to date: in cycles, and in us of the uptime */
	uint32_t seen;
	int64_t now;
	/* How far the conversion has come, and how long the lights were on while it counted */
	uint32_t into, own_us, lamp_us;
	/* When its own light was last put on, and when the conversion began, as now */
	int64_t lit, began;
	bool follows;
	unsigned first, count, busy_ms;
	unsigned takes_us;
	enum emul_bd1688_fault fault;
	struct emul_bd1688_counts counts;
};

static const uint8_t s_gain[] = { 1, 4, 32, 128 };
/* By how many millionths the light is stronger in the first COOL_US after a time without it, in the
 * second and so on */
#define COOL_US 40000
static const uint16_t s_cooled[] = { 600, 230, 130, 85, 55, 40, 30, 15 };

/* A wrist at rest, and its pulse, 60 beats a minute */
static void wrist(int64_t us, uint32_t *green, uint32_t *lamp, uint32_t *dark)
{
	uint32_t phase = us / 1000 % 1000;

	*green = 20000 + (phase < 200 ? phase : (1000 - phase) / 4);
	*lamp = 5000;
	*dark = 90;
}

static bool converts(const struct bd1688_emul_data *data)
{
	return (data->regs[AT(BD1688_CONTROL)] & 3) == 3;
}

static uint32_t scaled(const struct bd1688_emul_data *data, uint32_t us)
{
	return us * data->permille / 1000;
}

/* Put down the result of the conversion that is over */
static void finish(struct bd1688_emul_data *data, uint32_t window, uint32_t rest)
{
	uint32_t green, lamp, dark, cycles = 256 - data->regs[AT(BD1688_CYCLES)];
	uint64_t sum;
	int64_t n = (data->began - data->lit + COOL_US / 2) / COOL_US;

	(data->light ? data->light : wrist)(data->now - rest - window / 2, &green, &lamp, &dark);
	if (n < (int64_t)ARRAY_SIZE(s_cooled))
		green += (green * s_cooled[n] + USEC_PER_SEC / 2) / USEC_PER_SEC;
	sum = (uint64_t)dark * window * DRIVE_FULL;
	sum += (uint64_t)green * data->own_us;
	sum += (uint64_t)lamp * data->lamp_us * DRIVE_FULL;
	sum = sum * cycles * s_gain[data->regs[AT(BD1688_GAIN)] >> 2 & 3] /
	      ((uint64_t)window * DRIVE_FULL * CYCLES_FULL * GAIN_FULL);
	sys_put_le16(MIN(sum, MIN(cycles * 1024, UINT16_MAX)), &data->regs[AT(BD1688_RESULT)]);
	data->regs[AT(BD1688_STATUS)] |= BD1688_READY;
	if (data->follows)
		data->counts.free_running++;
	else
		data->counts.begun++;
	data->follows = true;
	data->began = data->now - rest;
	data->into = data->own_us = data->lamp_us = 0;
}

/* Bring it up to date, the lights as they have been since the last time */
static void advance(struct bd1688_emul_data *data)
{
	uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - data->seen);
	int64_t uptime = k_uptime_get() * USEC_PER_MSEC;

	data->seen += k_us_to_cyc_ceil32(us);
	data->now += us;
	/* The counter has gone round while nothing went on */
	if (data->now < uptime - 2000 || data->now > uptime + 2000)
		data->now = uptime;
	while (us && converts(data)) {
		uint32_t begin =
			scaled(data, WARM_US + CYCLE_US * (256 - data->regs[AT(BD1688_WAIT)]));
		uint32_t window = scaled(data, CYCLE_US * (256 - data->regs[AT(BD1688_CYCLES)]));
		uint32_t to = data->into < begin ? begin : begin + window;
		uint32_t step = MIN(us, to - data->into);

		if (data->into >= begin) {
			data->own_us += step * (data->regs[AT(BD1688_DRIVE)] & 0x0f);
			data->lamp_us += data->lamp ? step : 0;
		}
		data->into += step;
		us -= step;
		if (data->into == begin + window)
			finish(data, window, us);
	}
}

static void write(struct bd1688_emul_data *data, uint8_t reg, uint8_t val)
{
	bool was = converts(data), dark = !(data->regs[AT(BD1688_DRIVE)] & 0x0f);

	data->regs[AT(reg)] = val;
	if (reg == BD1688_DRIVE) {
		data->counts.highest_drive = MAX(data->counts.highest_drive, val);
		if (dark)
			data->lit = data->now;
	}
	if (!was && converts(data)) {
		data->regs[AT(BD1688_STATUS)] &= ~BD1688_READY;
		data->into = data->own_us = data->lamp_us = 0;
		data->began = data->now;
		data->follows = false;
	}
}

/* A register's number, and then bytes written to it or read from it on */
static int serve(struct bd1688_emul_data *data, struct i2c_msg *msgs, int num)
{
	uint8_t reg;

	if (num < 1 || (msgs[0].flags & I2C_MSG_READ) || msgs[0].len < 1)
		return -EIO;
	reg = msgs[0].buf[0];
	if (reg < FIRST || reg >= FIRST + REGS)
		return -EIO;
	if (num == 1) {
		/* Only the registers the host has: a wrong one is the driver's mistake */
		if (msgs[0].len != 2 || reg > BD1688_WAIT)
			return -EIO;
		write(data, reg, msgs[0].buf[1]);
		return 0;
	}
	if (num != 2 || !(msgs[1].flags & I2C_MSG_READ) || msgs[1].len > FIRST + REGS - reg)
		return -EIO;
	memcpy(msgs[1].buf, &data->regs[AT(reg)], msgs[1].len);
	return 0;
}

/*
 * As the watch's bus driver waits for a transfer that hangs: no thread of a lower priority runs in
 * the meantime. Halted, and not in a loop, which QEMU would take a second for every 30 ms of.
 */
static void hold_processor(unsigned ms)
{
	struct k_timer timer;
	unsigned key;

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

static int transfer(const struct emul *target, struct i2c_msg *msgs, int num, int addr)
{
	struct bd1688_emul_data *data = target->data;
	k_spinlock_key_t key;
	unsigned bytes = 0, busy_ms = 0;
	int rc = 0;

	ARG_UNUSED(addr);
	/* Each message has the chip's address before it */
	for (int i = 0; i < num; i++)
		bytes += 1 + msgs[i].len;
	/* What the chip does it does at the end of it */
	if (data->takes_us) {
		k_sched_lock();
		k_busy_wait(data->takes_us + bytes * BYTE_US_10 / 10);
		k_sched_unlock();
	}
	key = k_spin_lock(&data->lock);
	advance(data);
	data->counts.transfers++;
	data->counts.bytes += bytes;
	if (data->first) {
		data->first--;
	} else if (data->count) {
		if (data->count != UINT_MAX)
			data->count--;
		busy_ms = data->busy_ms;
		rc = -EIO;
	}
	if (!rc || data->fault == EMUL_BD1688_TAKEN) {
		int served = serve(data, msgs, num);

		rc = rc ? rc : served;
	}
	k_spin_unlock(&data->lock, key);
	if (busy_ms)
		hold_processor(busy_ms);
	return rc;
}

/* The lamp's pin was set, maybe to what it was */
static void switched(const struct device *port, struct gpio_callback *wire, gpio_port_pins_t pins)
{
	struct bd1688_emul_data *data = CONTAINER_OF(wire, struct bd1688_emul_data, wire);
	const struct gpio_dt_spec *lamp = data->target->cfg;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	ARG_UNUSED(pins);
	advance(data);
	data->lamp = gpio_emul_output_get(port, lamp->pin) == !(lamp->dt_flags & GPIO_ACTIVE_LOW);
	k_spin_unlock(&data->lock, key);
}

void emul_bd1688_light(const struct emul *target, emul_bd1688_light_t light)
{
	struct bd1688_emul_data *data = target->data;

	data->light = light;
}

void emul_bd1688_fail(const struct emul *target, unsigned first, unsigned count,
		      enum emul_bd1688_fault fault, unsigned busy_ms)
{
	struct bd1688_emul_data *data = target->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	data->first = first;
	data->count = count;
	data->fault = fault;
	data->busy_ms = busy_ms;
	k_spin_unlock(&data->lock, key);
}

void emul_bd1688_takes(const struct emul *target, unsigned us)
{
	struct bd1688_emul_data *data = target->data;

	data->takes_us = us;
}

void emul_bd1688_speed(const struct emul *target, unsigned permille)
{
	struct bd1688_emul_data *data = target->data;

	data->permille = permille;
}

void emul_bd1688_set(const struct emul *target, uint8_t reg, uint8_t val)
{
	struct bd1688_emul_data *data = target->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	advance(data);
	write(data, reg, val);
	k_spin_unlock(&data->lock, key);
}

uint8_t emul_bd1688_get(const struct emul *target, uint8_t reg)
{
	struct bd1688_emul_data *data = target->data;

	return data->regs[AT(reg)];
}

bool emul_bd1688_lit(const struct emul *target)
{
	struct bd1688_emul_data *data = target->data;

	return converts(data) && (data->regs[AT(BD1688_DRIVE)] & 0x0f);
}

struct emul_bd1688_counts emul_bd1688_counts(const struct emul *target)
{
	struct bd1688_emul_data *data = target->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);
	struct emul_bd1688_counts counts = data->counts;

	k_spin_unlock(&data->lock, key);
	return counts;
}

void emul_bd1688_reset_counts(const struct emul *target)
{
	struct bd1688_emul_data *data = target->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	data->counts = (struct emul_bd1688_counts){ 0 };
	k_spin_unlock(&data->lock, key);
}

static const struct i2c_emul_api api = { .transfer = transfer };

static int init(const struct emul *target, const struct device *parent)
{
	const struct gpio_dt_spec *lamp = target->cfg;
	struct bd1688_emul_data *data = target->data;

	ARG_UNUSED(parent);
	data->target = target;
	gpio_init_callback(&data->wire, switched, BIT(lamp->pin));
	(void)gpio_add_callback(lamp->port, &data->wire);
	data->permille = 1000;
	data->seen = k_cycle_get_32();
	data->now = k_uptime_get() * USEC_PER_MSEC;
	return 0;
}

#define BD1688_EMUL(n)                                                                    \
	static struct bd1688_emul_data data_##n;                                          \
	static const struct gpio_dt_spec lamp_##n = GPIO_DT_SPEC_INST_GET(n, lamp_gpios); \
	EMUL_DT_INST_DEFINE(n, init, &data_##n, &lamp_##n, &api, NULL)

DT_INST_FOREACH_STATUS_OKAY(BD1688_EMUL)
