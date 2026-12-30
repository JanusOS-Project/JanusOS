// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A FocalTech FT3168: read from the system work queue every 16 ms while the device is resumed. Of
 * the two contacts it tells, one is followed, by the number the controller gave it, and reported as
 * absolute X and Y with INPUT_BTN_TOUCH: a second finger, or the hand beside the first, does not
 * move it. Once it lifts, the other one, if still there, is a press of its own from the next read
 * on. A contact that is there as the device resumes lay there while nobody looked, and is not
 * reported until it lifts. From the third read in a row that fails, the controller is reset, and
 * the bus recovered if that is what failed; that is logged once, until it answers again, and tried
 * again ever more seldom (retry_ms()).
 *
 * Suspended, the controller is held in reset, with the bus and the supply let go. With
 * CONFIG_JANUS_TOUCH_WAKE it stays powered instead, and its interrupt reports the next touch as
 * INPUT_KEY_WAKEUP; that contact itself is not reported.
 *
 * A reset does nothing without the supply: one that no vin-supply names, as in JBM, is to be on
 * before device_init(). De-initialized, the controller is as when suspended, and the bus still, for
 * a program that starts another.
 */
#define DT_DRV_COMPAT focaltech_ft3168
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/pm/device.h>
#include <zephyr/pm/device_runtime.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(ft3168, CONFIG_INPUT_LOG_LEVEL);

/* From register 0x02: the number of contacts, then XH, XL, YH and YL of each, 6 registers apart.
 * The number of the contact is in the upper half of YH, 15 if there is none */
#define CONTACTS   2
#define CONTACT(n) (1 + 6 * (n))
#define FRAME	   (CONTACT(CONTACTS - 1) + 4)
#define NO_CONTACT 15
/* The frames after a resume in which a contact that was there before may still turn up */
#define SETTLE 3

struct config {
	struct i2c_dt_spec bus;
	struct gpio_dt_spec reset;
	const struct device *vin;
#ifdef CONFIG_JANUS_TOUCH_WAKE
	struct gpio_dt_spec irq;
#endif
	uint16_t width, height;
};

struct state {
	const struct device *dev;
	struct k_work_delayable work;
	atomic_t active;
	struct k_mutex gate;
#ifdef CONFIG_JANUS_TOUCH_WAKE
	struct gpio_callback edge;
	atomic_t armed, pending;
#endif
	/* The contact there is not reported until it lifts; the frames before one may be new */
	bool ignore;
	uint8_t settle;
	bool pressed, ready, resetting, bus_active, supplied;
	/* The number of the contact that is pressed */
	uint8_t id;
	unsigned failures;
};

static void release(struct state *s)
{
	if (s->pressed) {
		input_report_key(s->dev, INPUT_BTN_TOUCH, 0, true, K_FOREVER);
		s->pressed = false;
	}
}

/* Read the contacts in one transaction, so that they belong together. The FT3168 reports X first.
 * Reject invalid/sleep frames before masking the point count. */
static int sample(struct state *s)
{
	const struct config *c = s->dev->config;
	uint8_t p[FRAME];
	const uint8_t *at = NULL;
	int rc = i2c_burst_read_dt(&c->bus, 0x02, p, sizeof(p));
	bool any = false;
	unsigned x, y;
	if (rc)
		return rc;
	if (p[0] > CONTACTS)
		return -EBADMSG;
	if (s->ignore) {
		if (s->settle > 0)
			s->settle--;
		else if (p[0] == 0)
			s->ignore = false;
		return 0;
	}
	if (p[0] == 0) {
		release(s);
		return 0;
	}
	for (int i = 0; i < p[0] && at == NULL; i++) {
		const uint8_t *q = &p[CONTACT(i)];

		if (q[2] >> 4 == NO_CONTACT)
			continue;
		any = true;
		if (!s->pressed || q[2] >> 4 == s->id)
			at = q;
	}
	if (!any)
		return -EBADMSG;
	if (at == NULL) {
		release(s);
		return 0;
	}
	x = ((at[0] & 15) << 8) | at[1];
	y = ((at[2] & 15) << 8) | at[3];
	if (x >= c->width || y >= c->height)
		return -EBADMSG;
	if (!s->pressed)
		LOG_DBG("down %u %u, contact %u", x, y, at[2] >> 4);
	s->id = at[2] >> 4;
	input_report_abs(s->dev, INPUT_ABS_X, x, false, K_FOREVER);
	input_report_abs(s->dev, INPUT_ABS_Y, y, false, K_FOREVER);
	input_report_key(s->dev, INPUT_BTN_TOUCH, 1, true, K_FOREVER);
	s->pressed = true;
	return 0;
}

#ifdef CONFIG_JANUS_TOUCH_WAKE
static void request_wake(const struct device *dev)
{
	struct state *s = dev->data;

	if (atomic_cas(&s->armed, 1, 0)) {
		atomic_set(&s->pending, 1);
		k_work_reschedule(&s->work, K_NO_WAIT);
	}
}

static void touch_edge(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	struct state *s = CONTAINER_OF(cb, struct state, edge);

	ARG_UNUSED(port);
	ARG_UNUSED(pins);
	request_wake(s->dev);
}
#endif

/* Called under gate after the last scan. Leave the supply alone until
 * the dedicated bus has relinquished its pull-ups. */
static int park(struct state *s)
{
	const struct config *c = s->dev->config;
	int rc;

	release(s);
	s->ready = false;
	s->failures = 0;
#ifdef CONFIG_JANUS_TOUCH_WAKE
	if (s->resetting) {
		rc = gpio_pin_set_dt(&c->reset, 0);
		if (rc)
			return rc;
		s->resetting = false;
	}
	atomic_set(&s->armed, 1);
	rc = gpio_pin_interrupt_configure_dt(&c->irq, GPIO_INT_EDGE_TO_ACTIVE);
	if (rc) {
		atomic_clear(&s->armed);
		return rc;
	}
	rc = gpio_pin_get_dt(&c->irq);
	if (rc < 0)
		return rc;
	if (rc > 0)
		request_wake(s->dev);
#else
	if (!s->resetting) {
		rc = gpio_pin_set_dt(&c->reset, 1);
		if (rc)
			return rc;
		s->resetting = true;
	}
#endif
	if (s->bus_active) {
		rc = pm_device_runtime_put(c->bus.bus);
		if (rc < 0)
			return rc;
		s->bus_active = false;
	}
	if (!IS_ENABLED(CONFIG_JANUS_TOUCH_WAKE) && IS_ENABLED(CONFIG_REGULATOR) && s->supplied) {
		rc = regulator_disable(c->vin);
		if (rc)
			return rc;
		s->supplied = false;
	}
	return 0;
}

/*
 * How long the reset is held before the next try, by the reads that failed: soon at first, then for
 * half a minute once a second, then twice a minute. A controller that is not there never answers,
 * and on a bus held low each try takes the work queue some 90 ms and the I2C driver logs it.
 */
static unsigned int retry_ms(unsigned int failures)
{
	return failures <= 5 ? 5 : failures <= 30 ? 1000 : 30000;
}

/* Keep the work queue available during the pulse and startup delay. */
static void scan(struct state *s)
{
	const struct config *c = s->dev->config;
	int rc;
	unsigned delay = 16;

#ifdef CONFIG_JANUS_TOUCH_WAKE
	if (atomic_clear(&s->pending)) {
		gpio_pin_interrupt_configure_dt(&c->irq, GPIO_INT_DISABLE);
		s->ignore = true;
		s->settle = 0;
		if (!atomic_get(&s->active)) {
			input_report_key(s->dev, INPUT_KEY_WAKEUP, 1, true, K_FOREVER);
			input_report_key(s->dev, INPUT_KEY_WAKEUP, 0, true, K_FOREVER);
			return;
		}
	}
#endif
	if (!atomic_get(&s->active))
		return;
#ifdef CONFIG_JANUS_TOUCH_WAKE
	if (atomic_clear(&s->armed))
		gpio_pin_interrupt_configure_dt(&c->irq, GPIO_INT_DISABLE);
#endif
	if (s->resetting) {
		gpio_pin_set_dt(&c->reset, 0);
		s->resetting = false;
		k_work_schedule(&s->work, K_MSEC(160));
		return;
	}
	rc = sample(s);
	if (rc == 0) {
		if (!s->ready)
			LOG_INF("ready after %u errors", s->failures);
		s->ready = true;
		s->failures = 0;
	} else if (++s->failures >= 3) {
		release(s);
		s->ready = false;
		if (s->failures == 3)
			LOG_WRN("invalid scan %d, recovering", rc);
		gpio_pin_set_dt(&c->reset, 1);
		s->resetting = true;
		if (rc != -EBADMSG)
			(void)i2c_recover_bus(c->bus.bus);
		delay = retry_ms(s->failures);
	}
	k_work_schedule(&s->work, K_MSEC(delay));
}

static void poll_touch(struct k_work *work)
{
	struct state *s = CONTAINER_OF(k_work_delayable_from_work(work), struct state, work);

	k_mutex_lock(&s->gate, K_FOREVER);
	scan(s);
	k_mutex_unlock(&s->gate);
}

static int resume(struct state *s)
{
	const struct config *c = s->dev->config;
	bool enable = IS_ENABLED(CONFIG_REGULATOR) && c->vin && !s->supplied;
	int rc;

	if (enable) {
		rc = regulator_enable(c->vin);
		if (rc)
			return rc;
		s->supplied = true;
	}
	if (!s->bus_active) {
		rc = pm_device_runtime_get(c->bus.bus);
		if (rc < 0) {
			if (enable && !regulator_disable(c->vin))
				s->supplied = false;
			return rc;
		}
		s->bus_active = true;
	}
	s->ignore = true;
	s->settle = SETTLE;
	atomic_set(&s->active, 1);
	k_work_reschedule(&s->work, K_MSEC(5));
	return 0;
}

static int touch_pm(const struct device *dev, enum pm_device_action action)
{
	struct state *s = dev->data;
	int rc;

	if (action == PM_DEVICE_ACTION_RESUME)
		return resume(s);
	if (action != PM_DEVICE_ACTION_SUSPEND)
		return -ENOTSUP;

	/* Complete the bus handoff before the last owner drops the common supply. */
	if (k_mutex_lock(&s->gate, K_MSEC(75)))
		return -EBUSY;
	atomic_clear(&s->active);
	k_work_cancel_delayable(&s->work);
	rc = park(s);
	if (rc)
		resume(s);
	k_mutex_unlock(&s->gate);
	return rc;
}

static int init(const struct device *dev)
{
	const struct config *c = dev->config;
	struct state *s = dev->data;
	if (!i2c_is_ready_dt(&c->bus) || !gpio_is_ready_dt(&c->reset) ||
	    (c->vin && !device_is_ready(c->vin)))
		return -ENODEV;
	if (gpio_pin_configure_dt(&c->reset, GPIO_OUTPUT_ACTIVE))
		return -EIO;
	s->dev = dev;
	s->resetting = true;
#ifdef CONFIG_JANUS_TOUCH_WAKE
	if (!gpio_is_ready_dt(&c->irq))
		return -ENODEV;
	gpio_init_callback(&s->edge, touch_edge, BIT(c->irq.pin));
	if (gpio_pin_configure_dt(&c->irq, GPIO_INPUT | GPIO_PULL_UP) ||
	    gpio_add_callback_dt(&c->irq, &s->edge))
		return -EIO;
#endif
	k_mutex_init(&s->gate);
	k_work_init_delayable(&s->work, poll_touch);
	/* A runtime-managed consumer takes the first reference only after
	 * its shared rail has become available. */
	return pm_device_driver_init(dev, touch_pm);
}

/* Held in reset, and nothing scanned any more: with device power management, once suspended only */
static __maybe_unused int deinit(const struct device *dev)
{
	/* Suspended, its interrupt is still armed there, which nothing yet needs undone */
	if (IS_ENABLED(CONFIG_JANUS_TOUCH_WAKE))
		return -ENOTSUP;
	return pm_device_driver_deinit(dev, touch_pm);
}

static struct state state;
static const struct config config = { .bus = I2C_DT_SPEC_INST_GET(0),
				      .vin = DEVICE_DT_GET_OR_NULL(DT_INST_PHANDLE(0, vin_supply)),
#ifdef CONFIG_JANUS_TOUCH_WAKE
				      .irq = GPIO_DT_SPEC_INST_GET(0, int_gpios),
#endif
				      .reset = GPIO_DT_SPEC_INST_GET(0, reset_gpios),
				      .width = DT_INST_PROP(0, screen_width),
				      .height = DT_INST_PROP(0, screen_height) };
PM_DEVICE_DT_INST_DEFINE(0, touch_pm);
DEVICE_DT_INST_DEINIT_DEFINE(0, init, deinit, PM_DEVICE_DT_INST_GET(0), &state, &config,
			     POST_KERNEL, CONFIG_INPUT_INIT_PRIORITY, NULL);
