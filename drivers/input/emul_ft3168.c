// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * An FT3168 on Zephyr's emulated I2C bus, as the watch's answers. Without its supply it answers
 * nothing. With it, it is asleep in a state of its own, 0xfe in every register, until its reset
 * is held and let go with the supply on, and for BOOT_MS after that: a reset without the supply
 * does nothing, and is lost. Started, it tells its contacts from register 0x02 on, as many bytes
 * as are read.
 *
 * A pulse of the reset is seen by its level, looked at every LOOK_MS, as an emulated GPIO tells
 * nobody of an output that changes.
 */
#define DT_DRV_COMPAT focaltech_ft3168

#include "janus/drivers/emul_ft3168.h"

#include <zephyr/device.h>
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

/* The registers 0x00 to 0x0e: the mode, the gesture, the number of contacts, and six of each */
#define REGS	  15
#define NUMBER	  0x02
#define CONTACT	  0x03
#define PER_POINT 6
#define CONTACTS  2
/* The upper two bits of a contact's first register: it touches */
#define TOUCHES 0x80
/* Every register of a chip that was not started */
#define ASLEEP 0xfe
/* From the end of a reset until it answers as it should: the driver gives it 160 ms */
#define BOOT_MS 100
/* A transfer on a bus held low: the time-outs of the watch's I2C driver, busy all along */
#define STUCK_MS 60
/* How often the pins are looked at, within the 5 ms a driver holds the reset */
#define LOOK_MS 4

struct ft3168_emul_data {
	struct k_timer timer;
	struct k_spinlock lock;
	bool supply;
	/* As the reset was last seen; and a reset since the supply came on, from when it counts */
	bool held, started;
	int64_t up_at;
	enum emul_ft3168_fault fault;
	struct emul_ft3168_contact contacts[CONTACTS];
	struct emul_ft3168_count count;
};

struct ft3168_emul_cfg {
	struct gpio_dt_spec reset;
	/* The enable GPIO of its vin-supply, without a port if it has none */
	struct gpio_dt_spec vin;
};

/* Whether an output is driven active */
static bool driven(const struct gpio_dt_spec *pin)
{
	gpio_flags_t flags;

	if (gpio_emul_flags_get(pin->port, pin->pin, &flags) != 0 || !(flags & GPIO_OUTPUT))
		return false;
	return gpio_emul_output_get(pin->port, pin->pin) !=
	       ((pin->dt_flags & GPIO_ACTIVE_LOW) != 0);
}

/* With the lock held: what the pins did since the last look. True if the chip has power */
static bool look(const struct emul *target)
{
	const struct ft3168_emul_cfg *cfg = target->cfg;
	struct ft3168_emul_data *data = target->data;
	bool supply = cfg->vin.port != NULL ? driven(&cfg->vin) : data->supply;
	bool held = driven(&cfg->reset);

	if (!supply)
		data->started = false;
	if (data->held && !held) {
		if (supply) {
			data->count.resets++;
			data->started = true;
			data->up_at = k_uptime_get() + BOOT_MS;
		} else {
			data->count.unsupplied++;
		}
	}
	data->held = held;
	return supply;
}

static void tick(struct k_timer *timer)
{
	const struct emul *target = k_timer_user_data_get(timer);
	struct ft3168_emul_data *data = target->data;

	K_SPINLOCK(&data->lock) {
		(void)look(target);
	}
}

void emul_ft3168_supply(const struct emul *target, bool on)
{
	struct ft3168_emul_data *data = target->data;

	K_SPINLOCK(&data->lock) {
		/* A reset let go just before counts without it */
		(void)look(target);
		data->supply = on;
	}
}

void emul_ft3168_contacts(const struct emul *target, struct emul_ft3168_contact a,
			  struct emul_ft3168_contact b)
{
	struct ft3168_emul_data *data = target->data;

	K_SPINLOCK(&data->lock) {
		data->contacts[0] = a;
		data->contacts[1] = b;
	}
}

void emul_ft3168_break(const struct emul *target, enum emul_ft3168_fault fault)
{
	struct ft3168_emul_data *data = target->data;

	K_SPINLOCK(&data->lock) {
		data->fault = fault;
	}
}

void emul_ft3168_count(const struct emul *target, struct emul_ft3168_count *count)
{
	struct ft3168_emul_data *data = target->data;

	K_SPINLOCK(&data->lock) {
		(void)look(target);
		*count = data->count;
	}
}

/* With the lock held: the registers of a chip that is awake */
static void frame(struct ft3168_emul_data *data, uint8_t regs[REGS])
{
	uint8_t *p = &regs[CONTACT];

	memset(regs, 0, REGS);
	for (int i = 0; i < CONTACTS; i++) {
		const struct emul_ft3168_contact *c = &data->contacts[i];

		if (c->id < 0)
			continue;
		p[0] = TOUCHES | c->x >> 8;
		p[1] = c->x;
		p[2] = c->id << 4 | c->y >> 8;
		p[3] = c->y;
		p += PER_POINT;
		regs[NUMBER]++;
	}
	data->count.frames++;
}

static int ft3168_emul_transfer(const struct emul *target, struct i2c_msg *msgs, int num_msgs,
				int addr)
{
	struct ft3168_emul_data *data = target->data;
	uint8_t regs[REGS];
	bool stuck = false;
	int rc = 0;

	ARG_UNUSED(addr);
	memset(regs, ASLEEP, sizeof(regs));
	K_SPINLOCK(&data->lock) {
		bool supply = look(target);

		data->count.transfers++;
		stuck = data->fault == EMUL_FT3168_STUCK;
		if (!supply || data->held || stuck || data->fault == EMUL_FT3168_SILENT)
			rc = -EIO;
		else if (data->fault == EMUL_FT3168_WELL && data->started &&
			 k_uptime_get() >= data->up_at)
			frame(data, regs);
	}
	if (stuck)
		k_busy_wait(STUCK_MS * USEC_PER_MSEC);
	if (rc != 0)
		return rc;
	/* A register's number, then the bytes read from it on */
	if (num_msgs != 2 || (msgs[0].flags & I2C_MSG_READ) || msgs[0].len != 1 ||
	    !(msgs[1].flags & I2C_MSG_READ) || msgs[0].buf[0] + msgs[1].len > REGS)
		return -EIO;
	memcpy(msgs[1].buf, &regs[msgs[0].buf[0]], msgs[1].len);
	return 0;
}

static const struct i2c_emul_api ft3168_emul_api = {
	.transfer = ft3168_emul_transfer,
};

static int ft3168_emul_init(const struct emul *target, const struct device *parent)
{
	struct ft3168_emul_data *data = target->data;

	ARG_UNUSED(parent);
	for (int i = 0; i < CONTACTS; i++)
		data->contacts[i].id = -1;
	k_timer_init(&data->timer, tick, NULL);
	k_timer_user_data_set(&data->timer, (void *)target);
	k_timer_start(&data->timer, K_MSEC(LOOK_MS), K_MSEC(LOOK_MS));
	return 0;
}

#define FT3168_EMUL_VIN(n)                                                                      \
	COND_CODE_1(DT_INST_NODE_HAS_PROP(n, vin_supply),                                       \
		    (GPIO_DT_SPEC_GET_OR(DT_INST_PHANDLE(n, vin_supply), enable_gpios, { 0 })), \
		    ({ 0 }))

#define FT3168_EMUL(n)                                                                        \
	static struct ft3168_emul_data ft3168_emul_data_##n;                                  \
	static const struct ft3168_emul_cfg ft3168_emul_cfg_##n = {                           \
		.reset = GPIO_DT_SPEC_INST_GET(n, reset_gpios),                               \
		.vin = FT3168_EMUL_VIN(n),                                                    \
	};                                                                                    \
	EMUL_DT_INST_DEFINE(n, ft3168_emul_init, &ft3168_emul_data_##n, &ft3168_emul_cfg_##n, \
			    &ft3168_emul_api, NULL)

DT_INST_FOREACH_STATUS_OKAY(FT3168_EMUL)
