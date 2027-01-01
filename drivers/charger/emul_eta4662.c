// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * An ETA4662 on Zephyr's emulated I2C bus, as the HK10's answers: R00-R0B at their power-on
 * values (the datasheet's Table 5), R08, R09's faults and R0B read-only; a register number
 * written, then a byte read or written; and, as the chip on the watch does, only the first
 * byte of a read the register's, 0xff for each one after it. The part code is 0, the
 * ETA4662's. emul_eta4662_input() plays the chip's side: R08's input and charge state changed,
 * and nINT (int-gpios, on an emulated GPIO) pulsed low, as the chip does at each change.
 * emul_eta4662_silent() and emul_eta4662_stuck() make a chip that fails or hangs.
 * emul_eta4662_writes() counts what a driver sent it, for one that is to write nothing.
 */
#define DT_DRV_COMPAT eta_eta4662

#include "janus/drivers/emul_eta4662.h"

#include <zephyr/device.h>
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <errno.h>
#include <string.h>

LOG_MODULE_REGISTER(emul_eta4662, CONFIG_CHARGER_LOG_LEVEL);

#define REGS 12

/* R08: PG_STAT, the input good, and CHG_STAT, the charge's state */
#define R08	 0x08
#define PG_STAT	 BIT(1)
#define CHG_STAT GENMASK(4, 3)

struct eta4662_emul_data {
	uint8_t regs[REGS];
	int long_reads;
	int writes;
	bool silent;
	bool stuck;
};

struct eta4662_emul_cfg {
	/* nINT, if the chip has one wired */
	struct gpio_dt_spec irq;
};

static const uint8_t s_power_on[REGS] = {
	0x9f, 0xac, 0x0f, 0x91, 0xa3, 0x7a, 0xc0, 0x37, 0x00, 0x00, 0xe0, 0x00,
};

/* The bits the host may write, per register */
static const uint8_t s_writable[REGS] = {
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0xc0, 0xff, 0x00,
};

void emul_eta4662_set(const struct emul *target, uint8_t reg, uint8_t val)
{
	struct eta4662_emul_data *data = target->data;

	data->regs[reg] = val;
}

uint8_t emul_eta4662_get(const struct emul *target, uint8_t reg)
{
	struct eta4662_emul_data *data = target->data;

	return data->regs[reg];
}

int emul_eta4662_long_reads(const struct emul *target)
{
	struct eta4662_emul_data *data = target->data;

	return data->long_reads;
}

int emul_eta4662_writes(const struct emul *target)
{
	struct eta4662_emul_data *data = target->data;

	return data->writes;
}

void emul_eta4662_input(const struct emul *target, bool input, enum emul_eta4662_charge charge)
{
	const struct eta4662_emul_cfg *cfg = target->cfg;
	struct eta4662_emul_data *data = target->data;
	uint8_t was = data->regs[R08];
	gpio_flags_t flags;

	data->regs[R08] &= ~(PG_STAT | CHG_STAT);
	if (input)
		data->regs[R08] |= PG_STAT | FIELD_PREP(CHG_STAT, charge);
	if (data->regs[R08] == was || cfg->irq.port == NULL)
		return;
	/* Not yet an input, before the driver has started: it reads R08 as it starts */
	if (gpio_emul_flags_get(cfg->irq.port, cfg->irq.pin, &flags) != 0 || !(flags & GPIO_INPUT))
		return;
	/* Active low: a pulse low from high, which the driver takes as an edge to active */
	(void)gpio_emul_input_set(cfg->irq.port, cfg->irq.pin, 1);
	(void)gpio_emul_input_set(cfg->irq.port, cfg->irq.pin, 0);
	(void)gpio_emul_input_set(cfg->irq.port, cfg->irq.pin, 1);
}

enum emul_eta4662_charge emul_eta4662_charge(const struct emul *target)
{
	struct eta4662_emul_data *data = target->data;

	return (enum emul_eta4662_charge)FIELD_GET(CHG_STAT, data->regs[R08]);
}

bool emul_eta4662_has_input(const struct emul *target)
{
	struct eta4662_emul_data *data = target->data;

	return data->regs[R08] & PG_STAT;
}

void emul_eta4662_silent(const struct emul *target, bool silent)
{
	struct eta4662_emul_data *data = target->data;

	data->silent = silent;
}

void emul_eta4662_stuck(const struct emul *target)
{
	struct eta4662_emul_data *data = target->data;

	data->stuck = true;
}

static int eta4662_emul_transfer(const struct emul *target, struct i2c_msg *msgs, int num_msgs,
				 int addr)
{
	struct eta4662_emul_data *data = target->data;
	uint8_t reg;

	ARG_UNUSED(addr);
	/* A register's number and more in one write, whatever the chip then makes of it */
	if (num_msgs == 1 && !(msgs[0].flags & I2C_MSG_READ) && msgs[0].len > 1)
		data->writes++;
	if (data->stuck) {
		LOG_WRN("stuck, holding the bus");
		for (;;)
			k_sleep(K_FOREVER);
	}
	if (data->silent)
		return -EIO;
	if (num_msgs < 1 || (msgs[0].flags & I2C_MSG_READ) || msgs[0].len < 1)
		return -EIO;
	reg = msgs[0].buf[0];
	if (reg >= REGS)
		return -EIO;

	/* A register number and a byte written */
	if (num_msgs == 1) {
		if (msgs[0].len != 2)
			return -EIO;
		data->regs[reg] = (data->regs[reg] & ~s_writable[reg]) |
				  (msgs[0].buf[1] & s_writable[reg]);
		return 0;
	}

	/* A register number, then the bytes read */
	if (num_msgs != 2 || !(msgs[1].flags & I2C_MSG_READ) || msgs[1].len < 1)
		return -EIO;
	msgs[1].buf[0] = data->regs[reg];
	if (msgs[1].len > 1) {
		memset(&msgs[1].buf[1], 0xff, msgs[1].len - 1);
		data->long_reads++;
	}
	return 0;
}

static const struct i2c_emul_api eta4662_emul_api = {
	.transfer = eta4662_emul_transfer,
};

static int eta4662_emul_init(const struct emul *target, const struct device *parent)
{
	struct eta4662_emul_data *data = target->data;

	ARG_UNUSED(parent);
	memcpy(data->regs, s_power_on, sizeof(data->regs));
	return 0;
}

#define ETA4662_EMUL(n)                                                                          \
	static struct eta4662_emul_data eta4662_emul_data_##n;                                   \
	static const struct eta4662_emul_cfg eta4662_emul_cfg_##n = {                            \
		.irq = GPIO_DT_SPEC_INST_GET_OR(n, int_gpios, { 0 }),                            \
	};                                                                                       \
	EMUL_DT_INST_DEFINE(n, eta4662_emul_init, &eta4662_emul_data_##n, &eta4662_emul_cfg_##n, \
			    &eta4662_emul_api, NULL)

DT_INST_FOREACH_STATUS_OKAY(ETA4662_EMUL)
