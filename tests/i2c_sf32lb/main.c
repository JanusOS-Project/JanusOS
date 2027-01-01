// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The SF32LB I2C driver's bus recovery, on a bus that is there edge by edge: a chip which was
 * left in the middle of a byte gets the clocks it needs and no other, then its STOP.
 *
 * Chip and controller do what a Max+ board showed (tests/accel_board/): the SC7A20H goes on with
 * its next byte after a NACK, whose first bit it leaves up, and the controller's bus reset has ten
 * clocks and no STOP.
 */
#include <zephyr/device.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/kernel.h>
#include <register.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../common/check.h"
#include "registers/access.h"

#define ADDRESS	 0x19
#define WHO_AM_I 0x0f
#define PLAIN	 DEVICE_DT_GET(DT_NODELABEL(i2c_plain))
#define BUS	 DEVICE_DT_GET(DT_NODELABEL(i2c_chip))
#define PINS	 DEVICE_DT_GET(DT_NODELABEL(i2c_pins))
#define SDA	 BIT(0)
#define SCL	 BIT(1)
#define BOTH	 (SCL | SDA)
/* What the recovery may take for lines that stay down, far from the driver's 30 ms */
#define LIMIT_MS 5

int test_failures;

static int clock_on(const struct device *dev, clock_control_subsys_t clock)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(clock);
	return 0;
}

static DEVICE_API(clock_control, clock_api) = { .on = clock_on };
DEVICE_DT_DEFINE(DT_NODELABEL(i2c_clock), NULL, NULL, NULL, NULL, PRE_KERNEL_1, 0, &clock_api);

/* ---- the lines: a bit is up if everybody on it has let go */

enum {
	UNIT,
	UNIT_PLAIN,
	HAND,
	DRIVERS
};
static uint8_t s_drives[DRIVERS] = { BOTH, BOTH, BOTH };
/* The pads that are GPIOs, not the first controller's */
static uint8_t s_pads;

enum state {
	IDLE,
	GETS_ADDRESS,
	GETS_REGISTER,
	GETS_DATA,
	SENDS
};
static struct {
	/* LDO3 is on. Without it the lines are down, and the chip keeps its state. */
	bool on;
	/* Broken: SDA stays down whatever comes */
	bool stuck;
	enum state state;
	/* The place in the byte: 0 to 7 are its bits, 8 is the acknowledge */
	int place;
	uint8_t byte, sda;
	/* What it sends, all the time */
	uint8_t data;
	bool nacked;
	int clocks, starts, stops, written;
} s_chip = { .sda = SDA };

static uint8_t lines(void)
{
	uint8_t unit = (s_drives[UNIT] | s_pads) & (s_drives[HAND] | (~s_pads & BOTH));

	if (!s_chip.on)
		return 0;
	return unit & s_drives[UNIT_PLAIN] & (SCL | (s_chip.stuck ? 0 : s_chip.sda));
}

static void chip_scl_up(void)
{
	bool up = lines() & SDA;

	if (s_chip.state == SENDS)
		s_chip.nacked = s_chip.place == 8 && up;
	else if (s_chip.state != IDLE && s_chip.place < 8)
		s_chip.byte = s_chip.byte << 1 | up;
}

/* The clock of the acknowledge is over: what the next byte is */
static void chip_next_byte(void)
{
	if (s_chip.state == GETS_ADDRESS)
		s_chip.state = s_chip.byte & 1 ? SENDS : GETS_REGISTER;
	else if (s_chip.state == GETS_REGISTER)
		s_chip.state = GETS_DATA;
	else if (s_chip.state == GETS_DATA)
		s_chip.written++;
	s_chip.place = 0;
}

static void chip_scl_down(void)
{
	/* The first after a START begins the first bit */
	if (s_chip.state == IDLE || (s_chip.state == GETS_ADDRESS && s_chip.place < 0)) {
		s_chip.place = 0;
		return;
	}
	if (++s_chip.place > 8)
		chip_next_byte();
	if (s_chip.state != SENDS)
		s_chip.sda = s_chip.place == 8 ? 0 : SDA;
	else if (s_chip.place == 8 || (s_chip.place == 0 && s_chip.nacked))
		s_chip.sda = SDA;
	else
		s_chip.sda = s_chip.data >> (7 - s_chip.place) & 1;
	if (s_chip.state == GETS_ADDRESS && s_chip.place == 8 && s_chip.byte >> 1 != ADDRESS) {
		s_chip.state = IDLE;
		s_chip.sda = SDA;
	}
}

static void unit_watch(void);

/* Somebody has moved a line */
static void moved(uint8_t before)
{
	uint8_t now = lines();

	if (before & ~now & SCL) {
		s_chip.clocks++;
		chip_scl_down();
	} else if (now & ~before & SCL) {
		chip_scl_up();
	} else if (now & before & SCL && (now ^ before) & SDA) {
		s_chip.starts += !(now & SDA);
		s_chip.stops += !!(now & SDA);
		s_chip.state = now & SDA ? IDLE : GETS_ADDRESS;
		s_chip.place = -1;
		s_chip.nacked = false;
		s_chip.sda = SDA;
	}
	unit_watch();
}

static void drive(int who, uint8_t line, bool up)
{
	uint8_t before = lines();

	WRITE_BIT(s_drives[who], line == SCL, up);
	moved(before);
}

static void supply(bool on)
{
	uint8_t before = lines();

	s_chip.on = on;
	moved(before);
}

/* A bit out, and what the line is in its clock. SCL is down before and after. */
static bool clock_bit(int who, bool out)
{
	bool in;

	drive(who, SDA, out);
	drive(who, SCL, true);
	in = lines() & SDA;
	drive(who, SCL, false);
	return in;
}

static void start(int who)
{
	drive(who, SDA, true);
	drive(who, SCL, true);
	drive(who, SDA, false);
	drive(who, SCL, false);
}

static void stop(int who)
{
	drive(who, SDA, false);
	drive(who, SCL, true);
	drive(who, SDA, true);
}

/* True if it was acknowledged */
static bool byte_out(int who, uint8_t byte)
{
	for (int i = 7; i >= 0; i--)
		(void)clock_bit(who, byte >> i & 1);
	return !clock_bit(who, true);
}

static uint8_t byte_in(int who, bool nack)
{
	uint8_t byte = 0;

	for (int i = 0; i < 8; i++)
		byte = byte << 1 | clock_bit(who, true);
	(void)clock_bit(who, nack);
	return byte;
}

/* ---- the two controllers */

static struct unit {
	uint32_t reg[sizeof(I2C_TypeDef) / sizeof(uint32_t)];
	bool reads;
} s_units[HAND];

#define REG(unit, name) (unit)->reg[offsetof(I2C_TypeDef, name) / sizeof(uint32_t)]

static int unit_at(uintptr_t address)
{
	return address >= DT_REG_ADDR(DT_NODELABEL(i2c_plain)) ? UNIT_PLAIN : UNIT;
}

/* A line that is down without a START of its own: the bus is somebody else's until a STOP or the
 * unit's reset */
static void unit_watch(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(s_units); i++) {
		struct unit *unit = &s_units[i];

		if (REG(unit, CR) & I2C_CR_IUE && !(REG(unit, SR) & I2C_SR_UB) && lines() != BOTH)
			REG(unit, SR) |= I2C_SR_EBB;
	}
}

static void unit_interrupt(int who)
{
	if (REG(&s_units[who], SR) & REG(&s_units[who], IER))
		NVIC_SetPendingIRQ(who == UNIT ? DT_IRQN(DT_NODELABEL(i2c_chip)) :
						 DT_IRQN(DT_NODELABEL(i2c_plain)));
}

static void unit_transfer(int who, uint32_t tcr)
{
	struct unit *unit = &s_units[who];
	uint32_t status = I2C_SR_TE;
	bool nack = tcr & I2C_TCR_NACK;

	if (!(REG(unit, CR) & I2C_CR_IUE) || REG(unit, SR) & I2C_SR_EBB || !(tcr & I2C_TCR_TB))
		return;
	REG(unit, SR) |= I2C_SR_UB;
	if (tcr & I2C_TCR_START) {
		start(who);
		unit->reads = false;
	}
	if (unit->reads) {
		REG(unit, DBR) = byte_in(who, nack);
		status = I2C_SR_RF;
	} else {
		nack = !byte_out(who, REG(unit, DBR));
		if (nack)
			tcr |= I2C_TCR_STOP;
	}
	if (tcr & I2C_TCR_START)
		unit->reads = REG(unit, DBR) & 1;
	if (tcr & I2C_TCR_STOP) {
		stop(who);
		REG(unit, SR) &= ~I2C_SR_UB;
		status |= I2C_SR_MSD;
	}
	REG(unit, SR) = (REG(unit, SR) & ~I2C_SR_NACK) | status | (nack ? I2C_SR_NACK : 0);
	unit_interrupt(who);
}

uint32_t unit_read(uintptr_t address)
{
	struct unit *unit = &s_units[unit_at(address)];

	switch (address & 0x3ff) {
	case offsetof(I2C_TypeDef, BMR):
		return (lines() & SCL ? I2C_BMR_SCL : 0) | (lines() & SDA ? I2C_BMR_SDA : 0);
	default:
		return unit->reg[(address & 0x3ff) / sizeof(uint32_t)];
	}
}

void unit_write(uint32_t value, uintptr_t address)
{
	int who = unit_at(address);
	struct unit *unit = &s_units[who];

	switch (address & 0x3ff) {
	case offsetof(I2C_TypeDef, CR):
		if (value & I2C_CR_UR) {
			drive(who, SCL, true);
			drive(who, SDA, true);
			REG(unit, SR) = 0;
		} else if (value & I2C_CR_RSTREQ) {
			for (int i = 0; i < 10; i++) {
				drive(who, SCL, false);
				drive(who, SCL, true);
			}
		}
		REG(unit, CR) = value & ~I2C_CR_RSTREQ;
		unit_watch();
		break;
	case offsetof(I2C_TypeDef, SR):
		/* Written back they go, but for what the bus is and the last acknowledge was */
		REG(unit, SR) &= ~(value & ~(I2C_SR_UB | I2C_SR_EBB | I2C_SR_NACK));
		break;
	case offsetof(I2C_TypeDef, TCR):
		unit_transfer(who, value);
		break;
	case offsetof(I2C_TypeDef, IER):
		REG(unit, IER) = value;
		unit_interrupt(who);
		break;
	default:
		unit->reg[(address & 0x3ff) / sizeof(uint32_t)] = value;
		break;
	}
}

/* ---- the first one's pins as GPIOs */

static const struct gpio_driver_config pins_config = {
	.port_pin_mask = BOTH,
};
static struct gpio_driver_data pins_data;

static int pins_configure(const struct device *port, gpio_pin_t pin, gpio_flags_t flags)
{
	uint8_t before = lines();

	ARG_UNUSED(port);
	/* The chip pulls as well, and the driver has to see it */
	CHECK((flags & GPIO_OPEN_DRAIN) == GPIO_OPEN_DRAIN);
	CHECK(flags & GPIO_INPUT);
	CHECK(flags & GPIO_OUTPUT_INIT_HIGH);
	s_drives[HAND] |= BIT(pin);
	s_pads |= BIT(pin);
	moved(before);
	return 0;
}

static int pins_get(const struct device *port, gpio_port_value_t *value)
{
	ARG_UNUSED(port);
	*value = lines();
	return 0;
}

static int pins_masked(const struct device *port, gpio_port_pins_t mask, gpio_port_value_t value)
{
	ARG_UNUSED(port);
	for (uint8_t line = SDA; line <= SCL; line <<= 1)
		if (mask & line)
			drive(HAND, line, value & line);
	return 0;
}

static int pins_set(const struct device *port, gpio_port_pins_t pins)
{
	return pins_masked(port, pins, pins);
}

static int pins_clear(const struct device *port, gpio_port_pins_t pins)
{
	return pins_masked(port, pins, 0);
}

static DEVICE_API(gpio, pins_api) = {
	.pin_configure = pins_configure,
	.port_get_raw = pins_get,
	.port_set_masked_raw = pins_masked,
	.port_set_bits_raw = pins_set,
	.port_clear_bits_raw = pins_clear,
};
DEVICE_DT_DEFINE(DT_NODELABEL(i2c_pins), NULL, NULL, &pins_data, &pins_config, PRE_KERNEL_1, 0,
		 &pins_api);

int __real_pinctrl_configure_pins(const pinctrl_soc_pin_t *pins, uint8_t count, uintptr_t reg);
int __wrap_pinctrl_configure_pins(const pinctrl_soc_pin_t *pins, uint8_t count, uintptr_t reg);

int __wrap_pinctrl_configure_pins(const pinctrl_soc_pin_t *pins, uint8_t count, uintptr_t reg)
{
	uint8_t before = lines();

	s_pads = 0;
	moved(before);
	return __real_pinctrl_configure_pins(pins, count, reg);
}

/* ---- the recovery */

static void count_from_here(void)
{
	s_chip.clocks = 0;
	s_chip.starts = 0;
	s_chip.stops = 0;
	s_chip.written = 0;
}

/* A free bus and an idle chip that sends this */
static void fresh(uint8_t data)
{
	s_chip.state = IDLE;
	s_chip.sda = SDA;
	s_chip.data = data;
	count_from_here();
}

/* The controller goes away in this clock after the START of a read: both lines are let go */
static void cut_after(int clocks)
{
	const uint8_t out[] = { ADDRESS << 1, WHO_AM_I, ADDRESS << 1 | 1 };

	s_pads = BOTH;
	start(HAND);
	for (int i = 0; i < clocks - 1; i++) {
		int byte = i / 9, bit = i % 9;

		if (i == 18)
			start(HAND);
		(void)clock_bit(HAND, byte > 2 || bit == 8 || out[byte] >> (7 - bit) & 1);
	}
	drive(HAND, SDA, true);
	drive(HAND, SCL, true);
	s_pads = 0;
	count_from_here();
}

/* The recovery gives this many clocks, one START and one STOP, and the bus works after it */
static void recover(int clocks)
{
	uint8_t id = ~s_chip.data;

	CHECK_EQ(i2c_recover_bus(BUS), 0);
	CHECK_EQ(s_chip.clocks, clocks);
	CHECK_EQ(s_chip.starts, 1);
	CHECK_EQ(s_chip.stops, 1);
	CHECK_EQ(s_chip.state, IDLE);
	CHECK_EQ(s_chip.written, 0);
	CHECK_EQ(lines(), BOTH);
	CHECK_EQ(s_pads, 0);
	CHECK_EQ(i2c_reg_read_byte(BUS, ADDRESS, WHO_AM_I, &id), 0);
	CHECK_EQ(id, s_chip.data);
}

static void case_of(const char *what, uint8_t data, int place)
{
	static int before;

	if (test_failures > before)
		printf("  in %s, data %02x, place %d\n", what, data, place);
	before = test_failures;
}

/* The first bits a chip sends that are 0: the clocks until it lets go of SDA */
static int zeros(uint8_t data, int place)
{
	int count = 0;

	while (place < 8 && !(data >> (7 - place) & 1)) {
		place++;
		count++;
	}
	return count;
}

static void test_cut_in_data(uint8_t data)
{
	for (int place = 0; place < 9; place++) {
		fresh(data);
		cut_after(27 + place + 1);
		CHECK_EQ(s_chip.state, SENDS);
		CHECK_EQ(s_chip.place, place);
		CHECK_EQ(!(lines() & SDA), zeros(data, place) > 0);
		recover(zeros(data, place));
		case_of("a byte it sends", data, place);
	}
}

/* The chip acknowledges its address, the register, or its address for the read */
static void test_cut_in_acknowledge(uint8_t data)
{
	for (int byte = 0; byte < 3; byte++) {
		fresh(data);
		cut_after(9 * byte + 9);
		CHECK_EQ(s_chip.place, 8);
		CHECK_EQ(lines(), SCL);
		/* After its address for a read come the zeros of the byte */
		recover(1 + (byte == 2 ? zeros(data, 0) : 0));
		case_of("an acknowledge", data, byte);
	}
}

static void test_free_bus(void)
{
	fresh(0x11);
	recover(0);
	case_of("a free bus", 0x11, 0);
}

/* As the first after a power-off: the driver has started with its lines down */
static void test_supply_comes(void)
{
	uint8_t id;

	supply(true);
	fresh(0x11);
	CHECK(i2c_reg_read_byte(BUS, ADDRESS, WHO_AM_I, &id) != 0);
	recover(0);
	case_of("a supply that came", 0x11, 0);
}

static void test_lines_stay_down(void)
{
	int64_t t0;

	fresh(0x11);
	supply(false);
	count_from_here();
	t0 = k_uptime_get();
	CHECK_EQ(i2c_recover_bus(BUS), -EBUSY);
	CHECK(k_uptime_get() - t0 < LIMIT_MS);
	CHECK_EQ(s_pads, 0);
	CHECK_EQ(s_chip.clocks, 0);
	supply(true);
	count_from_here();
	recover(0);
	case_of("lines that stay down", 0x11, 0);
}

static void test_sda_stays_down(void)
{
	int64_t t0;

	fresh(0x11);
	s_chip.stuck = true;
	t0 = k_uptime_get();
	CHECK_EQ(i2c_recover_bus(BUS), -EBUSY);
	CHECK(k_uptime_get() - t0 < LIMIT_MS);
	CHECK_EQ(s_pads, 0);
	CHECK_EQ(s_chip.clocks, 9);
	s_chip.stuck = false;
	count_from_here();
	recover(0);
	case_of("an SDA that stays down", 0x11, 0);
}

/* A controller without the pins has its own reset of the bus, as before */
static void test_plain(void)
{
	uint8_t id = 0;

	fresh(0x11);
	CHECK_EQ(i2c_recover_bus(PLAIN), 0);
	CHECK_EQ(s_chip.clocks, 10);
	CHECK_EQ(s_chip.starts, 0);
	CHECK_EQ(i2c_reg_read_byte(PLAIN, ADDRESS, WHO_AM_I, &id), 0);
	CHECK_EQ(id, 0x11);
	case_of("a controller without the pins", 0x11, 0);
}

int main(void)
{
	if (!device_is_ready(BUS) || !device_is_ready(PLAIN) || !device_is_ready(PINS))
		return 1;
	test_supply_comes();
	test_free_bus();
	test_cut_in_data(0x11);
	test_cut_in_data(0x00);
	test_cut_in_acknowledge(0x11);
	test_cut_in_acknowledge(0x00);
	test_lines_stay_down();
	test_sda_stays_down();
	test_plain();
	printf("%d failure(s)\n", test_failures);
	exit(test_failures ? 1 : 0);
	return 0;
}
