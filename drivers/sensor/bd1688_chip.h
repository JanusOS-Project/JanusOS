/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The BD1688's registers, as they were measured on a watch (docs/architecture/heart-rate.md), and
 * the two things that both of its drivers do: reach it, and put it out.
 */
#ifndef DRIVERS_SENSOR_BD1688_CHIP_H
#define DRIVERS_SENSOR_BD1688_CHIP_H

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/kernel.h>

#include <errno.h>

#define BD1688_CONTROL 0x80
#define BD1688_CYCLES  0x81
#define BD1688_GAIN    0x82
#define BD1688_DRIVE   0x83
#define BD1688_UNKNOWN 0x84
#define BD1688_WAIT    0x85
#define BD1688_STATUS  0x92
#define BD1688_RESULT  0x94

/* BD1688_CONTROL: nothing at all; held, ready to begin; converting from that moment on */
#define BD1688_OFF     0x00
#define BD1688_HELD    0x0a
#define BD1688_CONVERT 0x0b
/* BD1688_STATUS: a result since the conversions began */
#define BD1688_READY BIT(0)

/* From the supply to the first transfer: what the accelerometer on the same supply and the same bus
 * is given (sc7a20h.c). Of this chip nothing is known but that it takes no longer */
#define BD1688_POWER_ON_MS 5

struct bd1688_wires {
	struct i2c_dt_spec bus;
	/* The second lamp */
	struct gpio_dt_spec lamp;
	/* NULL for a supply that is always there */
	const struct device *vin;
};

#define BD1688_WIRES_INST(i)                                                  \
	{                                                                     \
		.bus = I2C_DT_SPEC_INST_GET(i),                               \
		.lamp = GPIO_DT_SPEC_INST_GET(i, lamp_gpios),                 \
		.vin = DEVICE_DT_GET_OR_NULL(DT_INST_PHANDLE(i, vin_supply)), \
	}

/* Not every bus driver has a recovery. Those that do lock out the bus's other users. */
static inline int bd1688_free_bus(const struct bd1688_wires *w)
{
	int rc = i2c_recover_bus(w->bus.bus);

	return rc == -ENOSYS ? 0 : rc;
}

/* The supply on and the bus free: each of these is to be followed by one bd1688_release() */
static inline int bd1688_reach(const struct bd1688_wires *w)
{
	if (w->vin != NULL) {
		bool was_on;
		int rc;

		if (!IS_ENABLED(CONFIG_REGULATOR) || !device_is_ready(w->vin))
			return -ENODEV;
		was_on = regulator_is_enabled(w->vin);
		rc = regulator_enable(w->vin);
		if (rc)
			return rc;
		if (!was_on)
			k_msleep(BD1688_POWER_ON_MS);
	}
	/* The lines are low without the supply, which the controller takes for a bus in use until
	 * it is recovered; and a restart may have cut a transfer. A bus that stays down shows at
	 * the first one. */
	(void)bd1688_free_bus(w);
	return 0;
}

static inline void bd1688_release(const struct bd1688_wires *w)
{
	if (IS_ENABLED(CONFIG_REGULATOR) && w->vin != NULL)
		(void)regulator_disable(w->vin);
}

static inline int bd1688_write(const struct bd1688_wires *w, uint8_t reg, uint8_t val)
{
	return i2c_reg_write_byte_dt(&w->bus, reg, val);
}

/*
 * The chip's light off and its conversions ended. Both registers, whichever of them fails, as each
 * ends the light by itself, and once more if the bus can be freed
 */
static inline int bd1688_put_out(const struct bd1688_wires *w)
{
	int rc = 0;

	for (unsigned i = 0; i < 2; i++) {
		int drive = bd1688_write(w, BD1688_DRIVE, 0);
		int control = bd1688_write(w, BD1688_CONTROL, BD1688_OFF);

		rc = drive ? drive : control;
		if (!rc || bd1688_free_bus(w))
			break;
	}
	return rc;
}

#endif
