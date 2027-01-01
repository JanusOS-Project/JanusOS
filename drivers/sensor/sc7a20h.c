// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Silan SC7A20H accelerometer on I2C with a stream FIFO and INT1 watermark.
 */
/* SC7A20H. One fetch consumes one FIFO frame. The caller serializes fetch/get. */
#define DT_DRV_COMPAT silan_sc7a20h

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

LOG_MODULE_REGISTER(sc7a20h, CONFIG_SENSOR_LOG_LEVEL);

#define WHO_AM_I  0x0f
#define MODE	  0x1f
#define CTRL1	  0x20
#define CTRL2	  0x21
#define CTRL3	  0x22
#define CTRL4	  0x23
#define CTRL5	  0x24
#define CTRL6	  0x25
#define FIFO_CTRL 0x2e
#define FIFO_SRC  0x2f
#define AOI2_CFG  0x34
#define AOI2_SRC  0x35
#define AOI2_THS  0x36
#define AOI2_DUR  0x37
#define FIFO_DATA 0x69
#define VERSION	  0x70

#define FIFO_STREAM (BIT(7) | 3) /* INT1 on more than three samples */
#define FIFO_EMPTY  BIT(5)
#define FIFO_OVER   BIT(6)
#define FIFO_COUNT  GENMASK(4, 0)
#define FRAME_SIZE  6
#define CHUNK	    8

/* From the supply to the first read. The data sheet has no time for it, only that the chip then
 * loads its trim values. The one on a Max+ board answered after 0.6 ms. This is what Zephyr gives
 * the LIS2DH (AN5005), whose registers these are. The regulator's startup-delay-us does not do:
 * regulator_enable() leaves it out, and has nothing to wait for when the panel, on the same
 * supply, was first. */
#define POWER_ON_MS 5

struct sc_config {
	struct i2c_dt_spec bus;
	struct gpio_dt_spec irq;
	const struct device *vin;
};

struct sc_data {
	const struct device *dev;
	struct gpio_callback gpio;
	struct k_work work;
	struct k_mutex lock;
	const struct sensor_trigger *trigger;
	sensor_trigger_handler_t handler;
	uint8_t frames[CHUNK][FRAME_SIZE];
	uint8_t next;
	uint8_t count;
	bool running;
	bool idle;
};

static void notify(struct k_work *work)
{
	struct sc_data *data = CONTAINER_OF(work, struct sc_data, work);
	const struct sensor_trigger *trigger;
	const struct sc_config *cfg = data->dev->config;
	sensor_trigger_handler_t handler;

	k_mutex_lock(&data->lock, K_FOREVER);
	trigger = data->trigger;
	handler = data->handler;
	/* An old watermark can still be queued across a change of route. */
	if (data->idle && gpio_pin_get_dt(&cfg->irq) == 0)
		handler = NULL;
	k_mutex_unlock(&data->lock);
	if (handler)
		handler(data->dev, trigger);
}

static void interrupt(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	struct sc_data *data = CONTAINER_OF(cb, struct sc_data, gpio);

	ARG_UNUSED(port);
	ARG_UNUSED(pins);
	k_work_submit(&data->work);
}

/* INT1 has one owner. Keep the converter running across the switch to
 * preserve the high-pass reference. A latched AOI2 survives CPU wake latency.
 */
static int route(const struct device *dev, bool idle)
{
	const struct sc_config *cfg = dev->config;
	struct sc_data *data = dev->data;
	const uint8_t setup[][2] = {
		{ CTRL3, 0 },
		{ FIFO_CTRL, 0 },
		{ AOI2_CFG, 0 },
		{ CTRL5, idle ? BIT(1) : BIT(6) },
		{ AOI2_THS, 2 }, /* 64 mg at +/-4 g */
		{ AOI2_DUR, 1 },
		{ CTRL1, idle ? 0x27 : 0x47 },
		{ AOI2_CFG, idle ? 0x2a : 0 }, /* absolute X, Y or Z */
		{ FIFO_CTRL, idle ? 0 : FIFO_STREAM },
		{ CTRL3, idle ? BIT(5) : BIT(2) },
	};

	data->count = data->next = 0;
	for (size_t i = 0; i < ARRAY_SIZE(setup); i++) {
		int rc = i2c_reg_write_byte_dt(&cfg->bus, setup[i][0], setup[i][1]);

		if (rc)
			return rc;
		if (setup[i][0] == CTRL5) {
			uint8_t src;

			rc = i2c_reg_read_byte_dt(&cfg->bus, AOI2_SRC, &src);
			if (rc)
				return rc;
		}
	}
	data->idle = idle;
	return 0;
}

static int trigger_set(const struct device *dev, const struct sensor_trigger *trig,
		       sensor_trigger_handler_t handler)
{
	const struct sc_config *cfg = dev->config;
	struct sc_data *data = dev->data;
	bool idle = trig->type == SENSOR_TRIG_MOTION;
	int rc;

	if ((!idle && trig->type != SENSOR_TRIG_FIFO_WATERMARK) ||
	    trig->chan != SENSOR_CHAN_ACCEL_XYZ)
		return -ENOTSUP;
	k_mutex_lock(&data->lock, K_FOREVER);
	if (idle && handler && !data->running) {
		rc = -EACCES;
		goto out;
	}
	rc = gpio_pin_interrupt_configure_dt(&cfg->irq, GPIO_INT_DISABLE);
	if (rc)
		goto out;
	data->trigger = NULL;
	data->handler = NULL;
	if (!handler)
		goto out;
	if (idle != data->idle) {
		rc = route(dev, idle);
		if (rc) {
			data->running = false;
			goto out;
		}
	}
	rc = gpio_pin_interrupt_configure_dt(&cfg->irq, GPIO_INT_EDGE_TO_ACTIVE);
	if (!rc) {
		data->trigger = trig;
		data->handler = handler;
		/* Cover an edge between routing the event and enabling the GPIO. */
		if (idle && gpio_pin_get_dt(&cfg->irq) > 0)
			k_work_submit(&data->work);
	}
out:
	k_mutex_unlock(&data->lock);
	return rc;
}

static int configure(const struct device *dev, bool enable)
{
	const struct sc_config *cfg = dev->config;
	struct sc_data *data = dev->data;
	const uint8_t setup[][2] = {
		{ CTRL1, 0 },
		{ FIFO_CTRL, 0 }, /* stop and discard partial frames */
		{ MODE, 0 },
		{ CTRL3, 0 },
		{ AOI2_CFG, 0 },
		/* Run the high-pass filter during sampling so gravity has settled
		 * before arming AOI2. Keep unfiltered XYZ in the FIFO. */
		{ CTRL2, 0x72 },
		{ CTRL4, BIT(4) }, /* +/-4 g, 2 mg per left-aligned 12-bit count */
		{ CTRL5, BIT(6) }, /* FIFO enable */
		{ CTRL6, (cfg->irq.dt_flags & GPIO_ACTIVE_LOW) ? BIT(1) : 0 },
		{ CTRL3, BIT(2) }, /* INT1 watermark, 12-bit samples */
		{ FIFO_CTRL, FIFO_STREAM },
		{ CTRL1, 0x47 }, /* 50 Hz, all axes */
	};

	data->running = false;
	data->idle = false;
	data->count = data->next = 0;
	for (size_t i = 0; i < (enable ? ARRAY_SIZE(setup) : 2); i++) {
		int rc = i2c_reg_write_byte_dt(&cfg->bus, setup[i][0], setup[i][1]);

		if (rc)
			return rc;
	}
	data->running = enable;
	return 0;
}

static int attr_set(const struct device *dev, enum sensor_channel chan, enum sensor_attribute attr,
		    const struct sensor_value *value)
{
	struct sc_data *data = dev->data;
	const struct sc_config *cfg = dev->config;
	int rc;

	if (chan != SENSOR_CHAN_ACCEL_XYZ)
		return -ENOTSUP;
	if (attr == SENSOR_ATTR_BATCH_DURATION) {
		uint32_t ms = k_ticks_to_ms_near32(value->val1);

		/* The FIFO threshold is exclusive. Keep space for dispatch latency. */
		if (value->val2 || value->val1 <= 0 || ms < 20 || ms > 320 || ms % 20)
			return -EINVAL;
		k_mutex_lock(&data->lock, K_FOREVER);
		rc = !data->running || data->idle ?
			     -EACCES :
			     i2c_reg_write_byte_dt(&cfg->bus, FIFO_CTRL, BIT(7) | (ms / 20 - 1));
		k_mutex_unlock(&data->lock);
		return rc;
	}
	if (attr != SENSOR_ATTR_SAMPLING_FREQUENCY)
		return -ENOTSUP;
	if (value->val2 || (value->val1 != 0 && value->val1 != 50))
		return -EINVAL;
	k_mutex_lock(&data->lock, K_FOREVER);
	rc = configure(dev, value->val1 != 0);
	k_mutex_unlock(&data->lock);
	return rc;
}

static int fetch(const struct device *dev, enum sensor_channel chan)
{
	const struct sc_config *cfg = dev->config;
	struct sc_data *data = dev->data;
	uint8_t status;
	int rc;

	if (chan != SENSOR_CHAN_ALL && chan != SENSOR_CHAN_ACCEL_XYZ)
		return -ENOTSUP;
	if (!data->running || data->idle)
		return -EACCES;
	if (data->next == data->count) {
		uint8_t count;

		rc = i2c_reg_read_byte_dt(&cfg->bus, FIFO_SRC, &status);
		if (rc)
			return rc;
		if (status & FIFO_OVER)
			return -EOVERFLOW;
		count = MIN(status & FIFO_COUNT, CHUNK);
		if ((status & FIFO_EMPTY) || !count)
			return -EAGAIN;
		/* Repeated reads at 0x69 advance the FIFO, not the register address. */
		rc = i2c_burst_read_dt(&cfg->bus, FIFO_DATA, &data->frames[0][0],
				       count * FRAME_SIZE);
		if (rc) {
			data->next = data->count = 0;
			return rc;
		}
		data->count = count;
		data->next = 0;
	}
	data->next++;
	return 0;
}

static int channel_get(const struct device *dev, enum sensor_channel chan, struct sensor_value *val)
{
	struct sc_data *data = dev->data;

	if (chan != SENSOR_CHAN_ACCEL_XYZ)
		return -ENOTSUP;
	if (!data->next)
		return -ENODATA;
	for (int i = 0; i < 3; i++) {
		/* The FIFO port shifts out the high byte of each axis first. */
		int16_t raw = sys_get_be16(&data->frames[data->next - 1][2 * i]);
		int32_t mg = (raw >> 4) * 2;

		sensor_value_from_micro(&val[i], (int64_t)mg * SENSOR_G / 1000);
	}
	return 0;
}

/* Not every bus driver has a recovery. Those that do lock out the bus's other users. */
static int free_bus(const struct i2c_dt_spec *bus)
{
	int rc = i2c_recover_bus(bus->bus);

	return rc == -ENOSYS ? 0 : rc;
}

/* On a bus that is free this fails for a chip that needs longer than the wait, or one that lost its
 * clock in the middle of a byte and holds a line. Free the bus again and try once more. */
static int first_read(const struct i2c_dt_spec *bus, uint8_t *who)
{
	int rc = i2c_reg_read_byte_dt(bus, WHO_AM_I, who);

	if (rc != -EBUSY && rc != -EIO && rc != -ETIMEDOUT)
		return rc;
	LOG_WRN("first read failed (%d), recovering I2C", rc);
	rc = free_bus(bus);
	if (rc)
		return rc;
	k_msleep(POWER_ON_MS);
	return i2c_reg_read_byte_dt(bus, WHO_AM_I, who);
}

static int probe(const struct device *dev)
{
	const struct sc_config *cfg = dev->config;
	struct sc_data *data = dev->data;
	uint8_t who, version;
	int rc;

	if (!i2c_is_ready_dt(&cfg->bus) || !gpio_is_ready_dt(&cfg->irq))
		return -ENODEV;
	/* The lines were low while the supply was off. The controller takes that for a bus in use,
	 * and goes on so however long they are up: every transfer fails until it is recovered. */
	rc = cfg->vin ? free_bus(&cfg->bus) : 0;
	if (!rc)
		rc = first_read(&cfg->bus, &who);
	if (!rc)
		rc = i2c_reg_read_byte_dt(&cfg->bus, VERSION, &version);
	if (rc) {
		LOG_ERR("does not answer (%d)", rc);
		return rc;
	}
	if (who != 0x11 || version != 0x28) {
		LOG_ERR("answers with ID %02x, version %02x, not one of these", who, version);
		return -ENODEV;
	}
	data->dev = dev;
	k_mutex_init(&data->lock);
	k_work_init(&data->work, notify);
	rc = gpio_pin_configure_dt(&cfg->irq, GPIO_INPUT);
	if (rc)
		return rc;
	gpio_init_callback(&data->gpio, interrupt, BIT(cfg->irq.pin));
	return gpio_add_callback(cfg->irq.port, &data->gpio);
}

static int init(const struct device *dev)
{
	const struct sc_config *cfg = dev->config;
	int rc;

	if (!cfg->vin)
		return probe(dev);
	if (!IS_ENABLED(CONFIG_REGULATOR) || !device_is_ready(cfg->vin))
		return -ENODEV;
	/* Keep a reference through both modes. The display drops its own
	 * reference while this device must still detect the next movement. */
	rc = regulator_enable(cfg->vin);
	if (rc)
		return rc;
	k_msleep(POWER_ON_MS);
	rc = probe(dev);
	if (rc)
		regulator_disable(cfg->vin);
	return rc;
}

static DEVICE_API(sensor, api) = {
	.attr_set = attr_set,
	.sample_fetch = fetch,
	.channel_get = channel_get,
	.trigger_set = trigger_set,
};

#define SC_DEFINE(i)                                                                     \
	static const struct sc_config config_##i = {                                     \
		.vin = DEVICE_DT_GET_OR_NULL(DT_INST_PHANDLE(i, vin_supply)),            \
		.bus = I2C_DT_SPEC_INST_GET(i),                                          \
		.irq = GPIO_DT_SPEC_INST_GET(i, int_gpios),                              \
	};                                                                               \
	static struct sc_data data_##i;                                                  \
	SENSOR_DEVICE_DT_INST_DEFINE(i, init, NULL, &data_##i, &config_##i, POST_KERNEL, \
				     CONFIG_SENSOR_INIT_PRIORITY, &api);

DT_INST_FOREACH_STATUS_OKAY(SC_DEFINE)
