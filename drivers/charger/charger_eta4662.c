// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The HK10's charger, an ETA4662 on i2c3, behind Zephyr's charger interface: whether an input
 * is there, the charge's state and its faults, and charging turned on and off. At boot its
 * registers and status are logged as found, and the chip is set up. With
 * CONFIG_CHARGER_ETA4662_SETUP the setup writes the HK10's limits: the input's limit and DPM
 * voltage, the system's voltage, the battery's discharge limit and its regulation at 4.35 V, the
 * I2C watchdog and the NTC off, and charging on, at 8 mA, the current
 * while the screen is on, if an input is there. That setup is off by default: an image with it
 * once stopped on the watch, powered from a USB serial adapter's 5 V, while the chip was being
 * written, before the I2C driver's errors were seen (zephyr/patches 0013 to 0016); since, the
 * watch configurations enable setup after a successful probe.
 *
 * Once set up, with those limits or without, charging is never left off: CEB is cleared as the
 * setup ends, and again whenever the chip is found with it set.
 *
 * With CONFIG_CHARGER_ETA4662_AS_FOUND the chip is held as it was found until eta4662_set_up()
 * (janus/drivers/charger_eta4662.h): the part code says nothing of the watch or its battery. Until
 * then not one register is written, CEB neither, so that charging stays on or off as it was, and
 * the interrupt's pin, which may be anything on another watch, is not touched.
 *
 * With int-gpios (nINT, PA27 on the HK10, falling at each change of the input or the charge),
 * the state is read CHARGER_ETA4662_DEBOUNCE_MS after the last edge, to
 * wait out the bounce of a plug: the notifiers set through CHARGER_PROP_STATUS_NOTIFICATION
 * and CHARGER_PROP_ONLINE_NOTIFICATION are called, on the system work queue, when the status
 * or the input changed. Without it, the consumer reads the state when it wants it.
 *
 * The fast charge current (ICHG, R02[5:0], 8 mA + 8 mA a step, 456 mA at most) is
 * CHARGER_PROP_CONSTANT_CHARGE_CURRENT_UA, set and read: the power service switches it
 * between 8 mA with the screen on and 96 mA with it off.
 */

#define DT_DRV_COMPAT eta_eta4662

#include "janus/drivers/charger_eta4662.h"

#include <zephyr/device.h>
#include <zephyr/drivers/charger.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(charger, CONFIG_CHARGER_LOG_LEVEL);

#define REG_STATUS 0x08
#define REG_FAULT  0x09
/* R0B, the part's identification code: 0 for the ETA4662 */
#define REG_ID	  0x0b
#define REG_COUNT 0x0c

/* R01[3], CEB: charging off when set */
#define REG_POWER_ON 0x01
#define CEB	     BIT(3)
/* R02[5:0], ICHG: 8 mA + 8 mA a step */
#define REG_ICHG     0x02
#define ICHG	     GENMASK(5, 0)
#define ICHG_STEP_UA 8000
#define ICHG_MAX_UA  (ICHG_STEP_UA * 57)
/* R08: WTD_FAULT, PG_STAT, the input good, and CHG_STAT */
#define WTD_FAULT   BIT(7)
#define PG_STAT	    BIT(1)
#define CHG_STAT(v) (((v) >> 3) & 3)
#define CHG_NONE    0
#define CHG_PRE	    1
#define CHG_CHARGE  2
#define CHG_DONE    3
/* R09's faults, below EN_SHIP_DGL */
#define FAULTS	   GENMASK(5, 0)
#define VIN_FAULT  BIT(5)
#define THEM_SD	   BIT(4)
#define BAT_FAULT  BIT(3)
#define STMR_FAULT BIT(2)
#define NTC_HOT	   BIT(1)
#define NTC_COLD   BIT(0)

struct eta4662_config {
	struct i2c_dt_spec i2c;
	/* nINT, if the board wires it: falls at each change */
	struct gpio_dt_spec irq;
};

struct eta4662_data {
	const struct device *dev;
	struct gpio_callback cb;
	struct k_work_delayable debounce;
	charger_status_notifier_t on_status;
	charger_online_notifier_t on_online;
	/* What the consumer was last told, R08 as read */
	uint8_t r08;
	/* Not set up yet: nothing is written to the chip */
	bool held;
};

/* A field of a register: bits [msb:lsb] */
struct field {
	uint8_t reg;
	uint8_t msb;
	uint8_t lsb;
	uint8_t val;
};

/* The setup, in its order, with charging off first and ICHG at 8 mA */
static const struct field init_fields[] = {
	{ 0x01, 3, 3, 1 }, /* CEB: charging off */
	{ 0x00, 7, 4, 0xa }, /* VINDPM 4.68 V */
	{ 0x00, 3, 0, 0xf }, /* IIN_LIM 500 mA */
	{ 0x01, 7, 6, 0 }, /* TRST_DGL 8 s */
	{ 0x01, 5, 5, 0 }, /* TRST_DUR 2 s */
	{ 0x01, 4, 4, 0 }, /* EN_HIZ */
	{ 0x01, 2, 0, 7 }, /* VBAT_UVLO 3.03 V */
	{ 0x0a, 2, 2, 1 }, /* DIS_VDD */
	{ 0x0a, 3, 3, 0 }, /* SWITCH_MODE: normal power path */
	{ 0x02, 5, 0, 0 }, /* ICHG 8 mA */
	{ 0x03, 7, 4, 0xf }, /* IDSCHG 3.2 A */
	{ 0x03, 3, 0, 5 }, /* ITERM 11 mA */
	{ 0x04, 7, 2, 0x32 }, /* VBAT_REG 4.35 V */
	{ 0x04, 1, 1, 0 }, /* VBAT_PRE 2.8 V */
	{ 0x04, 0, 0, 0 }, /* VRECH 100 mV */
	{ 0x05, 6, 5, 0 }, /* WATCHDOG off */
	{ 0x07, 7, 7, 1 }, /* ENB_PCB_OTP: PCB over-temperature protection off */
	{ 0x07, 3, 0, 6 }, /* VSYS_REG 4.5 V */
	{ 0x06, 7, 7, 0 }, /* EN_NTC off: no NTC on the board */
	{ 0x09, 7, 6, 1 }, /* EN_SHIP_DGL 2 s */
};

static int field_write(const struct i2c_dt_spec *i2c, const struct field *f)
{
	uint8_t mask = GENMASK(f->msb, f->lsb);

	return i2c_reg_update_byte_dt(i2c, f->reg, mask, (f->val << f->lsb) & mask);
}

/*
 * Only the first register read may be retried. A transfer left in progress
 * across boot stages can wedge the bus. Never replay setup writes or a
 * read of the fault register, which can acknowledge latched faults.
 */
static int probe_first(const struct i2c_dt_spec *i2c, uint8_t *value)
{
	int rc = i2c_reg_read_byte_dt(i2c, 0, value);
	int recovery;

	if (rc != -EBUSY && rc != -EIO && rc != -ETIMEDOUT)
		return rc;
	LOG_WRN("first read failed (%d), recovering I2C", rc);
	recovery = i2c_recover_bus(i2c->bus);
	if (recovery && recovery != -ENOSYS)
		return recovery;
	return i2c_reg_read_byte_dt(i2c, 0, value);
}

/* The chip answers the second byte of a multi-byte read with 0xff. */
static int eta4662_dump(const struct i2c_dt_spec *i2c, bool probing)
{
	const char *when = probing ? "found" : "set up";
	uint8_t r[REG_COUNT];

	for (uint8_t i = 0; i < REG_COUNT; i++) {
		int rc;

		if (probing && i == 0)
			rc = probe_first(i2c, &r[i]);
		else
			rc = i2c_reg_read_byte_dt(i2c, i, &r[i]);
		if (rc) {
			LOG_ERR("R%02x not read (%d)", i, rc);
			return rc;
		}
	}
	LOG_INF("%s: input %s, charge state %u, fault %02x, charging %s", when,
		r[REG_STATUS] & PG_STAT ? "good" : "none", CHG_STAT(r[REG_STATUS]),
		(uint8_t)(r[REG_FAULT] & FAULTS), r[REG_POWER_ON] & CEB ? "off" : "on");
	LOG_HEXDUMP_INF(r, sizeof(r), "R00-R0B");
	if (r[REG_ID] != 0) {
		LOG_ERR("not an ETA4662: R0B %02x", r[REG_ID]);
		return -ENODEV;
	}
	return 0;
}

/* Off the input, discharging; on it, as CHG_STAT has it, not charging with CEB set too */
static enum charger_status status_of(uint8_t r08)
{
	if (!(r08 & PG_STAT))
		return CHARGER_STATUS_DISCHARGING;
	switch (CHG_STAT(r08)) {
	case CHG_PRE:
	case CHG_CHARGE:
		return CHARGER_STATUS_CHARGING;
	case CHG_DONE:
		return CHARGER_STATUS_FULL;
	default:
		return CHARGER_STATUS_NOT_CHARGING;
	}
}

/* The first fault R08 and R09 report, in the order of how much it matters */
static enum charger_health health_of(uint8_t r08, uint8_t r09)
{
	if (r09 & THEM_SD)
		return CHARGER_HEALTH_OVERHEAT;
	if (r09 & (VIN_FAULT | BAT_FAULT))
		return CHARGER_HEALTH_OVERVOLTAGE;
	if (r09 & NTC_HOT)
		return CHARGER_HEALTH_HOT;
	if (r09 & NTC_COLD)
		return CHARGER_HEALTH_COLD;
	if (r09 & STMR_FAULT)
		return CHARGER_HEALTH_SAFETY_TIMER_EXPIRE;
	if (r08 & WTD_FAULT)
		return CHARGER_HEALTH_WATCHDOG_TIMER_EXPIRE;
	return CHARGER_HEALTH_GOOD;
}

static int eta4662_get_prop(const struct device *dev, const charger_prop_t prop,
			    union charger_propval *val)
{
	const struct eta4662_config *config = dev->config;
	uint8_t r08, r09 = 0, r02;
	int rc;

	if (prop == CHARGER_PROP_CONSTANT_CHARGE_CURRENT_UA) {
		rc = i2c_reg_read_byte_dt(&config->i2c, REG_ICHG, &r02);
		if (rc == 0)
			val->const_charge_current_ua = ICHG_STEP_UA * (1 + (r02 & ICHG));
		return rc;
	}
	rc = i2c_reg_read_byte_dt(&config->i2c, REG_STATUS, &r08);
	if (rc == 0 && prop == CHARGER_PROP_HEALTH)
		rc = i2c_reg_read_byte_dt(&config->i2c, REG_FAULT, &r09);
	if (rc)
		return rc;

	switch (prop) {
	case CHARGER_PROP_ONLINE:
		val->online = r08 & PG_STAT ? CHARGER_ONLINE_FIXED : CHARGER_ONLINE_OFFLINE;
		return 0;
	case CHARGER_PROP_STATUS:
		val->status = status_of(r08);
		return 0;
	case CHARGER_PROP_HEALTH:
		val->health = health_of(r08, r09);
		return 0;
	default:
		return -ENOTSUP;
	}
}

/* The fast charge current, rounded down to its step, 8 mA at least */
static int set_current(const struct device *dev, uint32_t ua)
{
	const struct eta4662_config *config = dev->config;
	const struct eta4662_data *data = dev->data;
	uint8_t n;

	if (data->held)
		return -EACCES;
	if (ua > ICHG_MAX_UA)
		return -EINVAL;
	n = ua < 2 * ICHG_STEP_UA ? 0 : (uint8_t)(ua / ICHG_STEP_UA - 1);
	LOG_DBG("ICHG %u mA", (unsigned int)(ICHG_STEP_UA * (n + 1) / 1000));
	return i2c_reg_update_byte_dt(&config->i2c, REG_ICHG, ICHG, n);
}

/* The notifiers, called only with int-gpios; and the fast charge current */
static int eta4662_set_prop(const struct device *dev, const charger_prop_t prop,
			    const union charger_propval *val)
{
	const struct eta4662_config *config = dev->config;
	struct eta4662_data *data = dev->data;

	switch (prop) {
	case CHARGER_PROP_CONSTANT_CHARGE_CURRENT_UA:
		return set_current(dev, val->const_charge_current_ua);
	case CHARGER_PROP_STATUS_NOTIFICATION:
		if (config->irq.port == NULL)
			return -ENOTSUP;
		data->on_status = val->status_notification;
		return 0;
	case CHARGER_PROP_ONLINE_NOTIFICATION:
		if (config->irq.port == NULL)
			return -ENOTSUP;
		data->on_online = val->online_notification;
		return 0;
	default:
		return -ENOTSUP;
	}
}

/*
 * The state read once the edges have stopped: CEB cleared if the chip set it, and the
 * consumer told what changed
 */
static void debounced(struct k_work *work)
{
	struct eta4662_data *data =
		CONTAINER_OF(k_work_delayable_from_work(work), struct eta4662_data, debounce);
	const struct eta4662_config *config = data->dev->config;
	uint8_t r08, r01, was = data->r08;

	if (i2c_reg_read_byte_dt(&config->i2c, REG_STATUS, &r08) != 0)
		return;
	if (i2c_reg_read_byte_dt(&config->i2c, REG_POWER_ON, &r01) == 0 && (r01 & CEB)) {
		LOG_WRN("charging found off: on again");
		(void)i2c_reg_update_byte_dt(&config->i2c, REG_POWER_ON, CEB, 0);
	}
	data->r08 = r08;
	LOG_INF("input %s, charge state %u", r08 & PG_STAT ? "good" : "none", CHG_STAT(r08));
	if ((r08 ^ was) & PG_STAT && data->on_online)
		data->on_online(r08 & PG_STAT ? CHARGER_ONLINE_FIXED : CHARGER_ONLINE_OFFLINE);
	if (status_of(r08) != status_of(was) && data->on_status)
		data->on_status(status_of(r08));
}

/* nINT fell: read the state once it has been quiet for the debounce time */
static void on_irq(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	struct eta4662_data *data = CONTAINER_OF(cb, struct eta4662_data, cb);

	ARG_UNUSED(port);
	ARG_UNUSED(pins);
	k_work_reschedule(&data->debounce, K_MSEC(CONFIG_CHARGER_ETA4662_DEBOUNCE_MS));
}

static int irq_init(const struct device *dev)
{
	const struct eta4662_config *config = dev->config;
	struct eta4662_data *data = dev->data;
	int rc;

	if (config->irq.port == NULL)
		return 0;
	if (!gpio_is_ready_dt(&config->irq))
		return -ENODEV;
	rc = gpio_pin_configure_dt(&config->irq, GPIO_INPUT);
	if (rc)
		return rc;
	gpio_init_callback(&data->cb, on_irq, BIT(config->irq.pin));
	rc = gpio_add_callback_dt(&config->irq, &data->cb);
	return rc ? rc : gpio_pin_interrupt_configure_dt(&config->irq, GPIO_INT_EDGE_TO_ACTIVE);
}

/* R01's CEB: charging off when set */
static int eta4662_charge_enable(const struct device *dev, const bool enable)
{
	const struct eta4662_config *config = dev->config;
	const struct eta4662_data *data = dev->data;

	if (data->held)
		return -EACCES;
	return i2c_reg_update_byte_dt(&config->i2c, REG_POWER_ON, CEB, enable ? 0 : CEB);
}

static DEVICE_API(charger, eta4662_api) = {
	.get_property = eta4662_get_prop,
	.set_property = eta4662_set_prop,
	.charge_enable = eta4662_charge_enable,
};

/* Charging on, which nothing turns off again, and the interrupt set up */
static int start(const struct device *dev)
{
	const struct eta4662_config *config = dev->config;
	struct eta4662_data *data = dev->data;
	int rc;

	rc = i2c_reg_update_byte_dt(&config->i2c, REG_POWER_ON, CEB, 0);
	if (rc == 0)
		rc = i2c_reg_read_byte_dt(&config->i2c, REG_STATUS, &data->r08);
	if (rc == 0)
		rc = irq_init(dev);
	if (rc)
		LOG_ERR("not started (%d)", rc);
	return rc;
}

/* The chip set up, once it was found to be one: its limits if they are to be, then start() */
static int set_up(const struct device *dev)
{
	const struct eta4662_config *config = dev->config;
	uint8_t status, fault;
	int rc;

	if (!IS_ENABLED(CONFIG_CHARGER_ETA4662_SETUP))
		return start(dev);

	for (size_t i = 0; i < ARRAY_SIZE(init_fields); i++) {
		rc = field_write(&config->i2c, &init_fields[i]);
		if (rc) {
			LOG_ERR("R%02x not written (%d)", init_fields[i].reg, rc);
			return rc;
		}
	}
	/* Charging only with an input that is good and not faulty */
	rc = i2c_reg_read_byte_dt(&config->i2c, REG_STATUS, &status);
	if (rc == 0)
		rc = i2c_reg_read_byte_dt(&config->i2c, REG_FAULT, &fault);
	if (rc == 0 && (status & PG_STAT) && !(fault & BIT(5)))
		rc = i2c_reg_update_byte_dt(&config->i2c, REG_POWER_ON, CEB, 0);
	if (rc == 0)
		rc = eta4662_dump(&config->i2c, false);
	return rc ? rc : start(dev);
}

int eta4662_set_up(const struct device *dev)
{
	struct eta4662_data *data = dev->data;
	int rc;

	if (!device_is_ready(dev))
		return -ENODEV;
	if (!data->held)
		return 0;
	rc = set_up(dev);
	if (rc == 0)
		data->held = false;
	return rc;
}

static int eta4662_init(const struct device *dev)
{
	const struct eta4662_config *config = dev->config;
	struct eta4662_data *data = dev->data;
	int rc;

	data->dev = dev;
	data->held = IS_ENABLED(CONFIG_CHARGER_ETA4662_AS_FOUND);
	k_work_init_delayable(&data->debounce, debounced);
	if (!i2c_is_ready_dt(&config->i2c))
		return -ENODEV;
	rc = eta4662_dump(&config->i2c, true);
	if (rc)
		return rc;
	return data->held ? 0 : set_up(dev);
}

#define ETA4662_DEFINE(n)                                                                    \
	static const struct eta4662_config eta4662_config_##n = {                            \
		.i2c = I2C_DT_SPEC_INST_GET(n),                                              \
		.irq = GPIO_DT_SPEC_INST_GET_OR(n, int_gpios, { 0 }),                        \
	};                                                                                   \
	static struct eta4662_data eta4662_data_##n;                                         \
	DEVICE_DT_INST_DEFINE(n, eta4662_init, NULL, &eta4662_data_##n, &eta4662_config_##n, \
			      POST_KERNEL, CONFIG_CHARGER_ETA4662_INIT_PRIORITY, &eta4662_api);

DT_INST_FOREACH_STATUS_OKAY(ETA4662_DEFINE)
