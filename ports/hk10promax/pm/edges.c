// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Preserve short UI key presses through GPIO debounce after a retained wait.
 */

#include "edges.h"
#include "../../power.h"
#include "trace/power.h"
#include <zephyr/dt-bindings/gpio/gpio.h>
#include <zephyr/kernel.h>
#include <soc.h>

#define CROWN_KEY DT_ALIAS(crown_key)
#define LOWER_KEY DT_ALIAS(down_key)
#define PIN_OF(n, prop)         \
	(DT_GPIO_PIN(n, prop) + \
	 DT_PHA(DT_GPIO_CTLR(n, prop), sifli_pinmuxs, offset) / sizeof(uint32_t))
#define PIN(n)	PIN_OF(n, gpios)
#define EDGE(n) BIT(PIN(n) - 24)
#define KEYS	(EDGE(CROWN_KEY) | EDGE(LOWER_KEY))

BUILD_ASSERT(DT_ENUM_HAS_VALUE(DT_PARENT(CROWN_KEY), zephyr_suspend_action, none));
BUILD_ASSERT(PIN(CROWN_KEY) >= 24 && PIN(CROWN_KEY) <= 44);
BUILD_ASSERT(PIN(LOWER_KEY) >= 24 && PIN(LOWER_KEY) <= 44);
BUILD_ASSERT(DT_GPIO_FLAGS(CROWN_KEY, gpios) & GPIO_INT_WAKEUP);
BUILD_ASSERT(DT_GPIO_FLAGS(LOWER_KEY, gpios) & GPIO_INT_WAKEUP);

#ifdef CONFIG_JANUS_USAGE
#define WAKER(n, prop) \
	{ PIN_OF(n, prop), DT_GPIO_FLAGS(n, prop) & GPIO_INT_WAKEUP, DT_NODE_FULL_NAME(n) },
#define KEY(n)	  WAKER(n, gpios)
#define DEVICE(n) COND_CODE_1(DT_NODE_HAS_PROP(n, int_gpios), (WAKER(n, int_gpios)), ())

/* The keys, and every device with an interrupt pin: those that may end a sleep */
static const struct {
	uint8_t pin;
	bool wakes;
	const char *device;
} wakers[] = { DT_FOREACH_CHILD_STATUS_OKAY(DT_PARENT(CROWN_KEY), KEY)
		       DT_FOREACH_STATUS_OKAY_NODE(DEVICE) };

const char *wake_pin_device(uint32_t pins)
{
	for (size_t i = 0; i < ARRAY_SIZE(wakers); i++) {
		if (wakers[i].wakes && wakers[i].pin >= 24 && pins == BIT(wakers[i].pin - 24))
			return wakers[i].device;
	}
	return NULL;
}
#endif

static atomic_t latched;

/* Deliver key edges after Zephyr has announced elapsed time. */
static void deliver(struct k_work *work)
{
	ARG_UNUSED(work);
	port_wake_keys(atomic_clear(&latched));
}

static K_WORK_DEFINE(keys, deliver);

bool wake_keys_armed(void)
{
	return (sf32lb_pm_wake_pins() & KEYS) == KEYS;
}

bool wake_keys_pending(void)
{
	return atomic_get(&latched) != 0;
}

void wake_edges_replay(const struct sf32lb_wake *w)
{
	uint8_t mask = 0;

	/* A short press can end before gpio-keys debounces. Only the UI
	 * needs a separate press token. Devices receive ordinary GPIO IRQs. */
	if (w->pins & EDGE(CROWN_KEY))
		mask |= PORT_CROWN;
	if (w->pins & EDGE(LOWER_KEY))
		mask |= PORT_LOWER;
#ifdef CONFIG_JANUS_POWER_STATS
	if (w->entered)
		pmon_timer(w->rate_mhz, w->crystal, w->expired, mask, w->idle_us);
#endif
	if (mask) {
		atomic_or(&latched, mask);
		k_work_submit(&keys);
	}
}
