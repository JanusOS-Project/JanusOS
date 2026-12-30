// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * An interrupt on a local GPIO can wake the display before gpio-keys
 * finishes debouncing. Keep the normal input path for all UI actions.
 */

#include "wake_buttons.h"
#include "power.h"

#include <zephyr/drivers/gpio.h>
#ifdef CONFIG_JANUS_POWER_TRACE
#include "trace/power.h"
#endif

struct wake_button {
	struct gpio_callback callback;
	struct gpio_dt_spec pin;
	uint8_t mask;
};

static atomic_t waking;

bool port_button_waking(uint8_t mask)
{
	return (atomic_get(&waking) & mask) != 0;
}

static struct wake_button buttons[] = {
	{ .pin = GPIO_DT_SPEC_GET(DT_ALIAS(crown_key), gpios), .mask = PORT_CROWN },
	{ .pin = GPIO_DT_SPEC_GET(DT_ALIAS(down_key), gpios), .mask = PORT_LOWER },
};

static void changed(const struct device *port, struct gpio_callback *cb, gpio_port_pins_t pins)
{
	const struct wake_button *button = CONTAINER_OF(cb, struct wake_button, callback);
	bool idle = port_dark_idle();
	int pressed;

	ARG_UNUSED(port);
	ARG_UNUSED(pins);
	if (!idle && !port_button_waking(button->mask))
		return;
	/* A press can outlive the debounce window while the system
	 * queue is busy. Keep it consumed until physical release. */
	pressed = gpio_pin_get_dt(&button->pin);
	if (pressed == 0)
		atomic_and(&waking, ~button->mask);
	else if (pressed > 0 && idle) {
#ifdef CONFIG_JANUS_POWER_TRACE
		pmon_trigger(button->mask == PORT_CROWN ? PMON_CROWN : PMON_LOWER);
#endif
		atomic_or(&waking, button->mask);
		port_wake_keys(button->mask);
	}
}

int port_buttons_listen(void)
{
	size_t i;
	int rc;

	for (i = 0; i < ARRAY_SIZE(buttons); i++) {
		struct wake_button *button = &buttons[i];

		if (!gpio_is_ready_dt(&button->pin)) {
			rc = -ENODEV;
			goto failed;
		}
		gpio_init_callback(&button->callback, changed, BIT(button->pin.pin));
		rc = gpio_add_callback(button->pin.port, &button->callback);
		if (rc)
			goto failed;
	}
	return 0;

failed:
	while (i > 0) {
		struct wake_button *button = &buttons[--i];

		gpio_remove_callback(button->pin.port, &button->callback);
	}
	return rc;
}
