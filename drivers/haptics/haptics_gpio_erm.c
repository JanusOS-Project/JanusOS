// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A vibration motor switched by a GPIO, behind Zephyr's haptics interface: an ERM, the
 * spinning weight the HK10 has on PA20, driven high to run and low to stop, with no driver
 * chip, no PWM and no level (a strength would be a duty in software). haptics_start_output()
 * runs it, haptics_stop_output() stops it; a run nothing stops ends by itself after max-on-ms,
 * so that a caller that forgets the stop does not leave it running down the battery. The only
 * source is the GPIO itself, HAPTICS_SOURCE_CONTROL_PORT.
 *
 * A pulse may run while the display is off, and nothing says that the pin holds its level through
 * a sleep that isolates the pads: for as long as the motor runs, and no longer, the power states
 * the devicetree's zephyr,disabling-power-states names are kept out.
 */

#define DT_DRV_COMPAT gpio_erm

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/haptics.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/pm/policy.h>
#include <zephyr/sys/atomic.h>

LOG_MODULE_REGISTER(haptics, CONFIG_HAPTICS_LOG_LEVEL);

struct gpio_erm_config {
	struct gpio_dt_spec gpio;
	uint32_t max_on_ms;
};

struct gpio_erm_data {
	const struct device *dev;
	struct k_work_delayable cap;
	/* The motor runs, and the constraint on the power states is held once */
	atomic_t held;
};

/* A start may follow another, and a stop may meet the cap's: the constraint is held once */
static void gpio_erm_hold(const struct device *dev, bool on)
{
	struct gpio_erm_data *data = dev->data;

	if (atomic_set(&data->held, on) == (atomic_val_t)on)
		return;
	if (on)
		pm_policy_device_power_lock_get(dev);
	else
		pm_policy_device_power_lock_put(dev);
}

static int gpio_erm_stop(const struct device *dev)
{
	const struct gpio_erm_config *config = dev->config;
	struct gpio_erm_data *data = dev->data;
	int rc;

	(void)k_work_cancel_delayable(&data->cap);
	rc = gpio_pin_set_dt(&config->gpio, 0);
	gpio_erm_hold(dev, false);
	return rc;
}

/* max-on-ms after a start nothing stopped */
static void gpio_erm_cap(struct k_work *work)
{
	struct gpio_erm_data *data =
		CONTAINER_OF(k_work_delayable_from_work(work), struct gpio_erm_data, cap);
	const struct gpio_erm_config *config = data->dev->config;

	LOG_WRN("on for %u ms, not stopped: stopped", config->max_on_ms);
	(void)gpio_pin_set_dt(&config->gpio, 0);
	gpio_erm_hold(data->dev, false);
}

static int gpio_erm_start(const struct device *dev)
{
	const struct gpio_erm_config *config = dev->config;
	struct gpio_erm_data *data = dev->data;
	int rc;

	gpio_erm_hold(dev, true);
	rc = gpio_pin_set_dt(&config->gpio, 1);
	if (rc == 0)
		(void)k_work_reschedule(&data->cap, K_MSEC(config->max_on_ms));
	else
		gpio_erm_hold(dev, false);
	return rc;
}

static int gpio_erm_select_source(const struct device *dev, const enum haptics_source source,
				  const union haptics_config *const cfg)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(cfg);
	return source == HAPTICS_SOURCE_CONTROL_PORT ? 0 : -ENOTSUP;
}

static DEVICE_API(haptics, gpio_erm_api) = {
	.select_source = gpio_erm_select_source,
	.start_output = gpio_erm_start,
	.stop_output = gpio_erm_stop,
};

static int gpio_erm_init(const struct device *dev)
{
	const struct gpio_erm_config *config = dev->config;
	struct gpio_erm_data *data = dev->data;

	if (!gpio_is_ready_dt(&config->gpio)) {
		LOG_ERR("its GPIO is not ready");
		return -ENODEV;
	}
	data->dev = dev;
	k_work_init_delayable(&data->cap, gpio_erm_cap);
	return gpio_pin_configure_dt(&config->gpio, GPIO_OUTPUT_INACTIVE);
}

#define GPIO_ERM_DEFINE(n)                                                                      \
	static const struct gpio_erm_config gpio_erm_config_##n = {                             \
		.gpio = GPIO_DT_SPEC_INST_GET(n, gpios),                                        \
		.max_on_ms = DT_INST_PROP(n, max_on_ms),                                        \
	};                                                                                      \
	static struct gpio_erm_data gpio_erm_data_##n;                                          \
	DEVICE_DT_INST_DEFINE(n, gpio_erm_init, NULL, &gpio_erm_data_##n, &gpio_erm_config_##n, \
			      POST_KERNEL, CONFIG_HAPTICS_INIT_PRIORITY, &gpio_erm_api);

DT_INST_FOREACH_STATUS_OKAY(GPIO_ERM_DEFINE)
