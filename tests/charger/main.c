// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The ETA4662 driver (drivers/charger/charger_eta4662.c) against emulated chips
 * (drivers/charger/emul_eta4662.c), which answer a read of more than one byte as the watch's does:
 * what it reads at boot, register by register, and what it makes of the registers through Zephyr's
 * charger interface. With CONFIG_CHARGER_ETA4662_SETUP, the registers it leaves are the ones the
 * HK10 had after the watch's own firmware, as read on the watch. Either way charging is left on
 * (CEB clear), the fast charge current is set and read, and nINT, on an emulated GPIO, has the
 * notifiers called once the edges have been quiet for the debounce time.
 */
#include "janus/drivers/emul_eta4662.h"

#include <zephyr/device.h>
#include <zephyr/drivers/charger.h>
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/kernel.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define R01 0x01
#define R02 0x02
#define R08 0x08
#define R09 0x09
#define R0B 0x0b

/* R08's bits, as the datasheet's Table 14 has them */
#define WTD_FAULT   BIT(7)
#define PG_STAT	    BIT(1)
#define CHG_STAT(s) ((s) << 3)

static int test_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			test_failures++;                                         \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long _a = (long long)(a), _b = (long long)(b);                               \
		if (_a != _b) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, _a, _b);                                                       \
			test_failures++;                                                          \
		}                                                                                 \
	} while (0)

static const struct device *const s_dev = DEVICE_DT_GET(DT_NODELABEL(test_charger));
static const struct device *const s_other = DEVICE_DT_GET(DT_NODELABEL(other));
static const struct device *const s_plugged = DEVICE_DT_GET(DT_NODELABEL(plugged));
static const struct emul *const s_emul = EMUL_DT_GET(DT_NODELABEL(test_charger));
static const struct emul *const s_emul_other = EMUL_DT_GET(DT_NODELABEL(other));
static const struct emul *const s_emul_plugged = EMUL_DT_GET(DT_NODELABEL(plugged));

/* The registers at power-on (Table 5), and as the HK10's were after the watch's own firmware */
static const uint8_t s_power_on[12] = {
	0x9f, 0xac, 0x0f, 0x91, 0xa3, 0x7a, 0xc0, 0x37, 0x00, 0x00, 0xe0, 0x00,
};
static const uint8_t s_vendor[12] = {
	0xaf, 0x0f, 0x00, 0xf5, 0xc8, 0x1a, 0x40, 0xb6, 0x00, 0x40, 0xe4, 0x00,
};
/* R01's CEB, which the driver clears once started */
#define CEB BIT(3)

static void check_regs(const struct emul *e, const uint8_t want[12])
{
	for (uint8_t i = 0; i < 12; i++) {
		if (emul_eta4662_get(e, i) != want[i]) {
			printf("  R%02x %02x, not %02x\n", i, emul_eta4662_get(e, i), want[i]);
			test_failures++;
		}
	}
}

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;

	fn();
	printf("%s: %s\n", name, test_failures == before ? "ok" : "FAILED");
}

/* Fail the first transfer on one chip and every transfer on the other.
 * The emulated bus has no recovery method, so the retry is a plain read.
 */
static int s_attempts;

static int fail_probe(const struct emul *target, struct i2c_msg *msgs, int count, int addr)
{
	ARG_UNUSED(addr);
	if (target == s_emul_plugged && s_attempts == 2)
		return -ENOSYS;
	CHECK_EQ(count, 2);
	CHECK_EQ(msgs[0].len, 1);
	CHECK_EQ(msgs[0].buf[0], 0);
	s_attempts++;
	if (target != s_emul_plugged)
		return -EIO;
	return s_attempts == 1 ? -EBUSY : -ENOSYS;
}

static struct i2c_emul_api s_probe_fault = { .transfer = fail_probe };

static void test_unreachable(void)
{
	const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(silent));
	const struct emul *chip = EMUL_DT_GET(DT_NODELABEL(silent));

	s_attempts = 0;
	chip->bus.i2c->mock_api = &s_probe_fault;
	CHECK_EQ(device_init(dev), -EIO);
	chip->bus.i2c->mock_api = NULL;
	CHECK_EQ(s_attempts, 2);
	CHECK(!device_is_ready(dev));
	check_regs(chip, s_power_on);
}

/*
 * Up at boot, its registers read one at a time; the other part's chip not taken, and the one with
 * an input there taken, both brought up here (zephyr,deferred-init) once the chips are so
 */
static void test_boot(void)
{
	CHECK(device_is_ready(s_dev));
	emul_eta4662_set(s_emul_other, R0B, 0x5a);
	CHECK_EQ(device_init(s_other), -ENODEV);
	CHECK(!device_is_ready(s_other));
	emul_eta4662_set(s_emul_plugged, R08, PG_STAT);
	s_attempts = 0;
	s_emul_plugged->bus.i2c->mock_api = &s_probe_fault;
	CHECK_EQ(device_init(s_plugged), 0);
	s_emul_plugged->bus.i2c->mock_api = NULL;
	CHECK_EQ(s_attempts, 2);
	CHECK(device_is_ready(s_plugged));
	CHECK_EQ(emul_eta4662_long_reads(s_emul), 0);
	CHECK_EQ(emul_eta4662_long_reads(s_emul_other), 0);
	CHECK_EQ(emul_eta4662_long_reads(s_emul_plugged), 0);
}

/*
 * Without the setup, nothing written but CEB; with it, the original registers, CEB clear
 * whether an input is there or not
 */
static void test_setup(void)
{
	uint8_t want[12];

	memcpy(want, IS_ENABLED(CONFIG_CHARGER_ETA4662_SETUP) ? s_vendor : s_power_on,
	       sizeof(want));
	want[R01] &= ~CEB;
	check_regs(s_emul, want);
	/* The same with its input there */
	want[R08] = PG_STAT;
	check_regs(s_emul_plugged, want);
	if (!IS_ENABLED(CONFIG_CHARGER_ETA4662_SETUP))
		return;
	/* Another part: nothing written, CEB neither */
	for (uint8_t i = 0; i < 11; i++)
		CHECK_EQ(emul_eta4662_get(s_emul_other, i), s_power_on[i]);
}

static int prop(const struct device *dev, charger_prop_t p, union charger_propval *v)
{
	return charger_get_prop(dev, p, v);
}

static void test_online(void)
{
	union charger_propval v;

	emul_eta4662_set(s_emul, R08, 0);
	CHECK_EQ(prop(s_dev, CHARGER_PROP_ONLINE, &v), 0);
	CHECK_EQ(v.online, CHARGER_ONLINE_OFFLINE);
	emul_eta4662_set(s_emul, R08, PG_STAT);
	CHECK_EQ(prop(s_dev, CHARGER_PROP_ONLINE, &v), 0);
	CHECK_EQ(v.online, CHARGER_ONLINE_FIXED);
	/* Whatever else R08 says */
	emul_eta4662_set(s_emul, R08, (uint8_t)~PG_STAT);
	CHECK_EQ(prop(s_dev, CHARGER_PROP_ONLINE, &v), 0);
	CHECK_EQ(v.online, CHARGER_ONLINE_OFFLINE);
}

static void test_status(void)
{
	static const struct {
		uint8_t r08;
		enum charger_status want;
	} cases[] = {
		{ 0, CHARGER_STATUS_DISCHARGING },
		/* CHG_STAT without an input is not believed */
		{ CHG_STAT(2), CHARGER_STATUS_DISCHARGING },
		{ PG_STAT | CHG_STAT(0), CHARGER_STATUS_NOT_CHARGING },
		{ PG_STAT | CHG_STAT(1), CHARGER_STATUS_CHARGING },
		{ PG_STAT | CHG_STAT(2), CHARGER_STATUS_CHARGING },
		{ PG_STAT | CHG_STAT(3), CHARGER_STATUS_FULL },
	};
	union charger_propval v;

	for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
		emul_eta4662_set(s_emul, R08, cases[i].r08);
		CHECK_EQ(prop(s_dev, CHARGER_PROP_STATUS, &v), 0);
		CHECK_EQ(v.status, cases[i].want);
	}
}

static void test_health(void)
{
	static const struct {
		uint8_t r08, r09;
		enum charger_health want;
	} cases[] = {
		{ 0, 0, CHARGER_HEALTH_GOOD },
		/* EN_SHIP_DGL, R09's setting, is no fault */
		{ 0, 0xc0, CHARGER_HEALTH_GOOD },
		{ 0, BIT(5), CHARGER_HEALTH_OVERVOLTAGE },
		{ 0, BIT(4), CHARGER_HEALTH_OVERHEAT },
		{ 0, BIT(3), CHARGER_HEALTH_OVERVOLTAGE },
		{ 0, BIT(2), CHARGER_HEALTH_SAFETY_TIMER_EXPIRE },
		{ 0, BIT(1), CHARGER_HEALTH_HOT },
		{ 0, BIT(0), CHARGER_HEALTH_COLD },
		{ WTD_FAULT, 0, CHARGER_HEALTH_WATCHDOG_TIMER_EXPIRE },
		/* The worse of two */
		{ WTD_FAULT, BIT(4) | BIT(1), CHARGER_HEALTH_OVERHEAT },
	};
	union charger_propval v;

	for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
		emul_eta4662_set(s_emul, R08, cases[i].r08);
		emul_eta4662_set(s_emul, R09, cases[i].r09);
		CHECK_EQ(prop(s_dev, CHARGER_PROP_HEALTH, &v), 0);
		CHECK_EQ(v.health, cases[i].want);
	}
	emul_eta4662_set(s_emul, R08, 0);
	emul_eta4662_set(s_emul, R09, 0);
}

/* R01's CEB, and none of its other bits */
static void test_enable(void)
{
	emul_eta4662_set(s_emul, R01, 0xac);
	CHECK_EQ(charger_charge_enable(s_dev, true), 0);
	CHECK_EQ(emul_eta4662_get(s_emul, R01), 0xa4);
	CHECK_EQ(charger_charge_enable(s_dev, true), 0);
	CHECK_EQ(emul_eta4662_get(s_emul, R01), 0xa4);
	CHECK_EQ(charger_charge_enable(s_dev, false), 0);
	CHECK_EQ(emul_eta4662_get(s_emul, R01), 0xac);
	emul_eta4662_set(s_emul, R01, 0x53);
	CHECK_EQ(charger_charge_enable(s_dev, false), 0);
	CHECK_EQ(emul_eta4662_get(s_emul, R01), 0x5b);
}

/* ICHG, R02[5:0], 8 mA a step from 8 mA, and none of R02's other bits */
static void test_current(void)
{
	static const struct {
		uint32_t ua;
		uint8_t ichg;
		uint32_t got;
	} cases[] = {
		{ 96000, 11, 96000 },  { 8000, 0, 8000 },      { 0, 0, 8000 },
		{ 100000, 11, 96000 }, { 456000, 56, 456000 },
	};
	union charger_propval v;

	emul_eta4662_set(s_emul, R02, 0xc0);
	for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
		v.const_charge_current_ua = cases[i].ua;
		CHECK_EQ(charger_set_prop(s_dev, CHARGER_PROP_CONSTANT_CHARGE_CURRENT_UA, &v), 0);
		CHECK_EQ(emul_eta4662_get(s_emul, R02), 0xc0 | cases[i].ichg);
		CHECK_EQ(prop(s_dev, CHARGER_PROP_CONSTANT_CHARGE_CURRENT_UA, &v), 0);
		CHECK_EQ(v.const_charge_current_ua, cases[i].got);
	}
	v.const_charge_current_ua = 464000;
	CHECK_EQ(charger_set_prop(s_dev, CHARGER_PROP_CONSTANT_CHARGE_CURRENT_UA, &v), -EINVAL);
	CHECK_EQ(emul_eta4662_get(s_emul, R02), 0xc0 | 56);
}

static int s_statuses, s_onlines;
static enum charger_status s_status;
static enum charger_online s_online;

static void on_status(enum charger_status status)
{
	s_statuses++;
	s_status = status;
}

static void on_online(enum charger_online online)
{
	s_onlines++;
	s_online = online;
}

/* nINT falls: once low, then up again, as the chip pulses it */
static void edge(void)
{
	const struct device *gpio = DEVICE_DT_GET(DT_NODELABEL(test_gpio));

	gpio_emul_input_set(gpio, 3, 0);
	gpio_emul_input_set(gpio, 3, 1);
}

/*
 * The notifiers, once nINT has been quiet CONFIG_CHARGER_ETA4662_DEBOUNCE_MS: a plug that
 * bounces is read once; told only what changed; CEB found set is cleared
 */
static void test_irq(void)
{
	const struct device *gpio = DEVICE_DT_GET(DT_NODELABEL(test_gpio));
	union charger_propval v = { .status_notification = on_status };

	gpio_emul_input_set(gpio, 3, 1);
	emul_eta4662_set(s_emul, R08, 0);
	CHECK_EQ(charger_set_prop(s_dev, CHARGER_PROP_STATUS_NOTIFICATION, &v), 0);
	v.online_notification = on_online;
	CHECK_EQ(charger_set_prop(s_dev, CHARGER_PROP_ONLINE_NOTIFICATION, &v), 0);
	/* The state as the driver has it: read once more after edges that change nothing */
	edge();
	k_msleep(CONFIG_CHARGER_ETA4662_DEBOUNCE_MS + 50);
	s_statuses = s_onlines = 0;

	/* Plugged in, bouncing for 300 ms, an edge every 100 */
	emul_eta4662_set(s_emul, R08, PG_STAT | CHG_STAT(2));
	for (int i = 0; i < 4; i++) {
		edge();
		k_msleep(100);
	}
	CHECK_EQ(s_statuses, 0);
	CHECK_EQ(s_onlines, 0);
	k_msleep(CONFIG_CHARGER_ETA4662_DEBOUNCE_MS);
	CHECK_EQ(s_statuses, 1);
	CHECK_EQ(s_status, CHARGER_STATUS_CHARGING);
	CHECK_EQ(s_onlines, 1);
	CHECK_EQ(s_online, CHARGER_ONLINE_FIXED);

	/* Full: the status only, the input still there */
	emul_eta4662_set(s_emul, R08, PG_STAT | CHG_STAT(3));
	edge();
	edge();
	k_msleep(CONFIG_CHARGER_ETA4662_DEBOUNCE_MS + 50);
	CHECK_EQ(s_statuses, 2);
	CHECK_EQ(s_status, CHARGER_STATUS_FULL);
	CHECK_EQ(s_onlines, 1);

	/* Charging found off: on again */
	emul_eta4662_set(s_emul, R01, emul_eta4662_get(s_emul, R01) | CEB);
	edge();
	k_msleep(CONFIG_CHARGER_ETA4662_DEBOUNCE_MS + 50);
	CHECK_EQ(emul_eta4662_get(s_emul, R01) & CEB, 0);
	CHECK_EQ(s_statuses, 2);

	/* One short edge alone must deliver an unplug. */
	emul_eta4662_set(s_emul, R08, 0);
	edge();
	k_msleep(CONFIG_CHARGER_ETA4662_DEBOUNCE_MS + 50);
	CHECK_EQ(s_statuses, 3);
	CHECK_EQ(s_status, CHARGER_STATUS_DISCHARGING);
	CHECK_EQ(s_onlines, 2);
	CHECK_EQ(s_online, CHARGER_ONLINE_OFFLINE);
	CHECK_EQ(emul_eta4662_long_reads(s_emul), 0);
}

/* What it does not do: notifiers without nINT, other properties */
static void test_unsupported(void)
{
	union charger_propval v = { .status_notification = on_status };

	CHECK_EQ(charger_set_prop(s_plugged, CHARGER_PROP_STATUS_NOTIFICATION, &v), -ENOTSUP);
	v.online_notification = on_online;
	CHECK_EQ(charger_set_prop(s_plugged, CHARGER_PROP_ONLINE_NOTIFICATION, &v), -ENOTSUP);
	CHECK_EQ(prop(s_dev, CHARGER_PROP_PRESENT, &v), -ENOTSUP);
	CHECK_EQ(emul_eta4662_long_reads(s_emul), 0);
}

int main(void)
{
	run("boot", test_boot);
	run("unreachable", test_unreachable);
	run("setup", test_setup);
	run("online", test_online);
	run("status", test_status);
	run("health", test_health);
	run("enable", test_enable);
	run("current", test_current);
	run("irq", test_irq);
	run("unsupported", test_unsupported);
	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
	return 0;
}
