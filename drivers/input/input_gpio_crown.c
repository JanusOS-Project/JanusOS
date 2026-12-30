// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A mechanical crown can cross several phases within one kernel tick. Capture both
 * contacts in one port read on each edge. Whole detents and optional fine motion
 * use distinct axes, so a button menu can ignore partial movement.
 */
#define DT_DRV_COMPAT janus_gpio_crown

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/input/input.h>
#include <zephyr/pm/device.h>
#ifdef CONFIG_PINCTRL
#include <zephyr/drivers/pinctrl.h>
#endif
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(input_gpio_crown, CONFIG_INPUT_LOG_LEVEL);

struct crown_config {
	struct gpio_dt_spec pin[2];
	uint16_t axis;
	int phase_axis;
#ifdef CONFIG_PINCTRL
	const struct pinctrl_dev_config *pins;
#endif
};

struct crown_data {
	struct gpio_callback cb;
	const struct device *dev;
	uint8_t prev;
	int8_t travel;
	bool synced;
	atomic_t tracking;
};

#define REST 3

static int read_phase(const struct crown_config *cfg)
{
	gpio_port_value_t value;
	int rc = gpio_port_get(cfg->pin[0].port, &value);

	if (rc)
		return rc;
	return (!!(value & BIT(cfg->pin[0].pin))) | (!!(value & BIT(cfg->pin[1].pin)) << 1);
}

static void report_motion(const struct crown_data *data, int axis, int amount)
{
	if (axis >= 0 && amount && input_report_rel(data->dev, axis, amount, true, K_NO_WAIT))
		LOG_WRN_RATELIMIT("Crown input queue full");
}

static void edge(const struct device *port, struct gpio_callback *cb, gpio_port_pins_t pins)
{
	/* A is bit zero. Positive rotation follows 3, 2, 0, 1, 3. */
	static const int8_t delta[4][4] = {
		{ 0, 1, -1, 0 },
		{ -1, 0, 0, 1 },
		{ 1, 0, 0, -1 },
		{ 0, -1, 1, 0 },
	};
	struct crown_data *data = CONTAINER_OF(cb, struct crown_data, cb);
	const struct crown_config *cfg = data->dev->config;
	int phase;
	int prev = data->prev;
	int travel;

	ARG_UNUSED(port);
	ARG_UNUSED(pins);
	if (!atomic_get(&data->tracking))
		return;
	phase = read_phase(cfg);
	if (phase < 0) {
		report_motion(data, cfg->phase_axis, -data->travel);
		data->travel = 0;
		data->synced = false;
		LOG_WRN_RATELIMIT("Cannot read crown contacts");
		return;
	}
	data->prev = phase;
	if (!data->synced) {
		data->synced = phase == REST;
		return;
	}
	if (prev == phase)
		return;
	if ((prev ^ phase) == 3) {
		/* Withdraw only this incomplete cycle and resync at the next detent. */
		report_motion(data, cfg->phase_axis, -data->travel);
		data->travel = 0;
		data->synced = phase == REST;
		LOG_WRN_RATELIMIT("Crown skipped a phase");
		return;
	}
	/* Bounce and partial turns cancel as the contacts retrace the same path. */
	data->travel += delta[prev][phase];
	report_motion(data, cfg->phase_axis, delta[prev][phase]);
	if (phase != REST)
		return;
	travel = data->travel;
	data->travel = 0;
	if (travel != 4 && travel != -4)
		return;
	report_motion(data, cfg->axis, travel / 4);
}

static int contacts(const struct crown_config *cfg, bool active)
{
	int rc;

#ifdef CONFIG_PINCTRL
	if (cfg->pins) {
		rc = pinctrl_apply_state(cfg->pins,
					 active ? PINCTRL_STATE_DEFAULT : PINCTRL_STATE_SLEEP);
		if (rc || !active)
			return rc;
	}
#endif
	for (int i = 0; i < 2; i++) {
		const struct gpio_dt_spec *spec = &cfg->pin[i];

		/* Do not inherit a devicetree pull when disconnecting. */
		rc = active ? gpio_pin_configure_dt(spec, GPIO_INPUT) :
			      gpio_pin_configure(spec->port, spec->pin, GPIO_DISCONNECTED);
		if (rc)
			return rc;
	}
	return 0;
}

static int interrupts(const struct crown_config *cfg, gpio_flags_t flags)
{
	int first = gpio_pin_interrupt_configure_dt(&cfg->pin[0], flags);
	int second = gpio_pin_interrupt_configure_dt(&cfg->pin[1], flags);

	return first ? first : second;
}

/* Inputs can move while the display is dark. An incomplete turn on
 * either side of suspend must never complete the previous turn. */
static int enable(const struct device *dev)
{
	const struct crown_config *cfg = dev->config;
	struct crown_data *data = dev->data;
	int rc = contacts(cfg, true);

	if (rc)
		return rc;
	rc = interrupts(cfg, GPIO_INT_EDGE_BOTH);
	if (rc)
		return rc;
	rc = read_phase(cfg);
	if (rc < 0)
		return rc;
	data->travel = 0;
	data->prev = rc;
	data->synced = rc == REST;
	atomic_set(&data->tracking, 1);
	return 0;
}

#ifdef CONFIG_PM_DEVICE
static int disable(const struct device *dev)
{
	const struct crown_config *cfg = dev->config;
	struct crown_data *data = dev->data;
	int rc;

	atomic_clear(&data->tracking);
	rc = interrupts(cfg, GPIO_INT_DISABLE);
	return rc ? rc : contacts(cfg, false);
}

static int crown_pm(const struct device *dev, enum pm_device_action action)
{
	int rc;

	switch (action) {
	case PM_DEVICE_ACTION_SUSPEND:
		rc = disable(dev);
		if (rc && enable(dev))
			LOG_ERR("cannot restore crown contacts");
		return rc;
	case PM_DEVICE_ACTION_RESUME:
		rc = enable(dev);
		if (rc && disable(dev))
			LOG_ERR("cannot park crown contacts");
		return rc;
	default:
		return -ENOTSUP;
	}
}
#endif

static int crown_init(const struct device *dev)
{
	const struct crown_config *cfg = dev->config;
	struct crown_data *data = dev->data;
	const struct device *port = cfg->pin[0].port;
	int rc;

	if (!device_is_ready(port))
		return -ENODEV;
	data->dev = dev;
	gpio_init_callback(&data->cb, edge, BIT(cfg->pin[0].pin) | BIT(cfg->pin[1].pin));
	rc = gpio_add_callback(port, &data->cb);
	if (rc)
		return rc;
	rc = enable(dev);
	if (rc) {
		interrupts(cfg, GPIO_INT_DISABLE);
		gpio_remove_callback(port, &data->cb);
	}
	return rc;
}

#ifdef CONFIG_PINCTRL
#define CROWN_PINS(n) IF_ENABLED(DT_INST_NODE_HAS_PROP(n, pinctrl_0), (PINCTRL_DT_INST_DEFINE(n);))
#define CROWN_CFG(n)                                                                          \
	COND_CODE_1(DT_INST_NODE_HAS_PROP(n, pinctrl_0), (PINCTRL_DT_INST_DEV_CONFIG_GET(n)), \
		    (NULL))
#else
#define CROWN_PINS(n)
#endif

#define CROWN_INIT(n)                                                                       \
	BUILD_ASSERT(DT_INST_PROP_OR(n, phase_axis, -1) != DT_INST_PROP(n, zephyr_axis));   \
	BUILD_ASSERT(DT_SAME_NODE(DT_GPIO_CTLR_BY_IDX(DT_DRV_INST(n), gpios, 0),            \
				  DT_GPIO_CTLR_BY_IDX(DT_DRV_INST(n), gpios, 1)));          \
	BUILD_ASSERT(DT_INST_GPIO_PIN_BY_IDX(n, gpios, 0) !=                                \
		     DT_INST_GPIO_PIN_BY_IDX(n, gpios, 1));                                 \
	CROWN_PINS(n)                                                                       \
	PM_DEVICE_DT_INST_DEFINE(n, crown_pm);                                              \
	static struct crown_data data_##n;                                                  \
	static const struct crown_config cfg_##n = {                                        \
		.pin = { GPIO_DT_SPEC_INST_GET_BY_IDX(n, gpios, 0),                         \
			 GPIO_DT_SPEC_INST_GET_BY_IDX(n, gpios, 1) },                       \
		.phase_axis = DT_INST_PROP_OR(n, phase_axis, -1),                           \
		.axis = DT_INST_PROP(n, zephyr_axis),                                       \
		IF_ENABLED(CONFIG_PINCTRL, (.pins = CROWN_CFG(n)))                          \
	};                                                                                  \
	DEVICE_DT_INST_DEFINE(n, crown_init, PM_DEVICE_DT_INST_GET(n), &data_##n, &cfg_##n, \
			      POST_KERNEL, CONFIG_INPUT_INIT_PRIORITY, NULL);

DT_INST_FOREACH_STATUS_OKAY(CROWN_INIT)
