// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * "probe", each line run as the web page's are: what it refuses, what it prints, and what a panel
 * sees of it. The pins are a panel's that answers a read over them on D3 or on D0, the bus one that
 * keeps what was written.
 */
#include "shell/shell.h"

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_utils.h>
#include <zephyr/drivers/mspi.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	CS,
	CLK,
	D0,
	D1,
	D3 = 5,
	RESET,
	TE,
	SUPPLY,
	IO
};

static int failures;
static char out[DFU_SHELL_OUTPUT + 1];

static void expect(bool ok, const char *what)
{
	if (ok)
		return;
	printf("  FAIL: %s\n", what);
	failures++;
}

static int run(const char *line)
{
	const struct dfu_shell *sh = janus_shell();
	size_t len = 0;
	bool cut = false;
	int64_t start = k_uptime_get();
	int rc = sh->run(line, out, sizeof(out) - 1, &len, &cut, sh->user);

	out[len] = '\0';
	printf("> %s: %d, %u bytes, %u ms\n%s", line, rc, (unsigned int)len,
	       (unsigned int)(k_uptime_get() - start), out);
	expect(!cut, "the output is cut");
	expect(k_uptime_get() - start < 2500, "it takes too long");
	return rc;
}

static void gives(const char *line, int rc, const char *text)
{
	int got = run(line);

	expect(got == rc, "what it returned");
	if (strstr(out, text) == NULL) {
		printf("  not there: %s\n", text);
		failures++;
	}
}

/* ---- the pins, and the panel behind them */

struct pins {
	struct gpio_driver_data common;
	sys_slist_t callbacks;
	uint32_t driven, level, up, down;
	bool edges;
};

static const struct gpio_driver_config pins_config = { .port_pin_mask = BIT_MASK(10) };
static struct pins pins;

/* The word a read begins with, its length, how many clocks the panel lets go by after it, and the
 * line it answers on */
static struct {
	uint32_t word;
	unsigned int bits, dummy, line;
	uint32_t shift;
	unsigned int clocks;
	bool driving, bit;
} panel;
static const uint8_t answer[] = { 0x80, 0xa5, 0x01 };

static bool level(unsigned int pin)
{
	if (pins.driven & BIT(pin))
		return pins.level & BIT(pin);
	if (panel.driving && pin == panel.line)
		return panel.bit;
	return pins.up & BIT(pin);
}

static void clocked(bool high)
{
	unsigned int n = panel.clocks - panel.bits - panel.dummy;

	if (high) {
		if (panel.clocks++ < panel.bits)
			panel.shift = panel.shift << 1 | level(D0);
		expect(!panel.driving || !(pins.driven & BIT(panel.line)),
		       "both ends drive the line");
		return;
	}
	panel.driving = panel.clocks >= panel.bits + panel.dummy && panel.shift == panel.word &&
			n < 8 * sizeof(answer) && level(RESET) && level(SUPPLY) && level(IO);
	panel.bit = panel.driving && (answer[n / 8] >> (7 - n % 8) & 1);
}

static void moved(uint32_t before)
{
	uint32_t change = before ^ pins.level;

	if (change & BIT(CS)) {
		panel.shift = panel.clocks = 0;
		panel.driving = false;
	}
	if ((change & BIT(CLK)) && !(pins.level & BIT(CS)) && (pins.driven & BIT(CS)))
		clocked(pins.level & BIT(CLK));
}

static int pin_configure(const struct device *port, gpio_pin_t pin, gpio_flags_t flags)
{
	ARG_UNUSED(port);
	WRITE_BIT(pins.driven, pin, flags & GPIO_OUTPUT);
	WRITE_BIT(pins.up, pin, flags & GPIO_PULL_UP);
	if (flags & GPIO_OUTPUT_INIT_HIGH)
		pins.level |= BIT(pin);
	else if (flags & GPIO_OUTPUT_INIT_LOW)
		pins.level &= ~BIT(pin);
	return 0;
}

static int get_raw(const struct device *port, gpio_port_value_t *value)
{
	ARG_UNUSED(port);
	*value = 0;
	for (unsigned int i = 0; i < 10; i++)
		*value |= level(i) ? BIT(i) : 0;
	return 0;
}

static int set_masked(const struct device *port, gpio_port_pins_t mask, gpio_port_value_t value)
{
	uint32_t before = pins.level;

	ARG_UNUSED(port);
	pins.level = (pins.level & ~mask) | (value & mask);
	moved(before);
	return 0;
}

static int set_bits(const struct device *port, gpio_port_pins_t which)
{
	return set_masked(port, which, which);
}

static int clear_bits(const struct device *port, gpio_port_pins_t which)
{
	return set_masked(port, which, 0);
}

static int toggle(const struct device *port, gpio_port_pins_t which)
{
	return set_masked(port, which, ~pins.level);
}

static int interrupt(const struct device *port, gpio_pin_t pin, enum gpio_int_mode mode,
		     enum gpio_int_trig trig)
{
	ARG_UNUSED(port);
	ARG_UNUSED(trig);
	if (pin == TE)
		pins.edges = mode != GPIO_INT_MODE_DISABLED;
	return 0;
}

static int callback(const struct device *port, struct gpio_callback *cb, bool add)
{
	ARG_UNUSED(port);
	return gpio_manage_callback(&pins.callbacks, cb, add);
}

static DEVICE_API(gpio, pins_api) = {
	.pin_configure = pin_configure,
	.port_get_raw = get_raw,
	.port_set_masked_raw = set_masked,
	.port_set_bits_raw = set_bits,
	.port_clear_bits_raw = clear_bits,
	.port_toggle_bits = toggle,
	.pin_interrupt_configure = interrupt,
	.manage_callback = callback,
};

DEVICE_DT_DEFINE(DT_NODELABEL(lcd_pins), NULL, NULL, &pins, &pins_config, PRE_KERNEL_1, 0,
		 &pins_api);

/* The TE: so many edges each millisecond that is a multiple of every */
static unsigned int te_every, te_burst;

static void te_tick(struct k_timer *timer)
{
	static unsigned int ms;

	ARG_UNUSED(timer);
	if (te_every == 0 || ++ms % te_every != 0)
		return;
	for (unsigned int i = 0; i < te_burst && pins.edges; i++)
		gpio_fire_callbacks(&pins.callbacks, DEVICE_DT_GET(DT_NODELABEL(lcd_pins)),
				    BIT(TE));
}

static K_TIMER_DEFINE(te_timer, te_tick, NULL);

/* ---- the bus */

static struct {
	uint32_t freq, addr, x, y, w, h, pixels, wrong;
	uint8_t data[64];
	size_t len;
	uint16_t colour;
	int fail;
} bus;

static int bus_dev_config(const struct device *dev, const struct mspi_dev_id *id,
			  const enum mspi_dev_cfg_mask mask, const struct mspi_dev_cfg *cfg)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(id);
	ARG_UNUSED(mask);
	bus.freq = cfg->freq;
	return 0;
}

static int bus_transceive(const struct device *dev, const struct mspi_dev_id *id,
			  const struct mspi_xfer *req)
{
	const struct mspi_xfer_packet *pkt = req->packets;

	ARG_UNUSED(dev);
	ARG_UNUSED(id);
	if (pkt->dir == MSPI_RX) {
		memset(pkt->data_buf, 0xff, pkt->num_bytes);
		return 0;
	}
	if (bus.fail)
		return bus.fail;
	bus.addr = (uint32_t)pkt->cmd << 24 | pkt->address;
	if (bus.addr == 0x32002c00) {
		const uint16_t *px = (const uint16_t *)pkt->data_buf;

		for (size_t i = 0; i < pkt->num_bytes / 2; i++)
			bus.wrong += px[i] != bus.colour;
		bus.wrong += pkt->num_bytes != bus.w * bus.h * 2;
		bus.pixels += pkt->num_bytes / 2;
		return 0;
	}
	bus.len = pkt->num_bytes;
	memcpy(bus.data, pkt->data_buf, MIN(bus.len, sizeof(bus.data)));
	if (bus.addr == 0x02002a00) {
		bus.x = sys_get_be16(&bus.data[0]);
		bus.w = sys_get_be16(&bus.data[2]) - bus.x + 1;
	} else if (bus.addr == 0x02002b00) {
		bus.y = sys_get_be16(&bus.data[0]);
		bus.h = sys_get_be16(&bus.data[2]) - bus.y + 1;
	}
	return 0;
}

static DEVICE_API(mspi, bus_api) = {
	.dev_config = bus_dev_config,
	.transceive = bus_transceive,
};

DEVICE_DT_DEFINE(DT_NODELABEL(lcd_bus), NULL, NULL, NULL, NULL, POST_KERNEL,
		 CONFIG_MSPI_INIT_PRIORITY, &bus_api);

/* ---- */

static void test_read(void)
{
	panel.word = 0x0300da00;
	panel.bits = 32;
	panel.line = D3;
	gives("probe lcd read da 3", 0, "D3 80 a5 01, 80 a5 01: answers\n");
	expect(strstr(out, "sent 0300da00, 0 dummy") != NULL, "the word");
	expect(strstr(out, "D0 ff ff ff, 00 00 00: floats\n") != NULL, "a line nobody drives");
	panel.line = D0;
	panel.dummy = 8;
	gives("probe lcd read 0xDA 3 8", 0, "D0 80 a5 01, 80 a5 01: answers\n");
	panel.word = 0x0300da01;
	gives("probe lcd read da01 2 8", 0, "D0 80 a5, 80 a5: answers\n");
	panel.word = 0x04;
	panel.bits = 9;
	panel.dummy = 1;
	gives("probe lcd read1 3 4 3 1", 0, "D0 80 a5 01, 80 a5 01: answers\n");
	panel.bits = 8;
	panel.dummy = 0;
	gives("probe lcd read1 4 04 3", 0, "D0 80 a5 01, 80 a5 01: answers\n");
	expect(strstr(out, "D1") == NULL, "D1 is D/C");
	gives("probe lcd read da 32 32", 0, "D1 ff");
	expect(level(CS), "the chip select is left");

	gives("probe lcd read zz 3", -EINVAL, "zz: a hexadecimal number");
	gives("probe lcd read da 33", -EINVAL, "from 1 to 32");
	gives("probe lcd read da 0", -EINVAL, "from 1 to 32");
	gives("probe lcd read 10000 1", -EINVAL, "from 0 to ffff");
	gives("probe lcd read da -1", -EINVAL, "from 1 to 32");
	gives("probe lcd read1 5 04 3", -EINVAL, "from 3 to 4");
}

static void test_write(void)
{
	char line[256] = "probe lcd write c0 ";

	gives("probe lcd write 51 ff", 0, "sent 02005100 and 1 bytes");
	expect(bus.addr == 0x02005100 && bus.len == 1 && bus.data[0] == 0xff, "a write");
	gives("probe lcd write 11", 0, "sent 02001100 and 1 bytes");
	expect(bus.addr == 0x02001100 && bus.len == 1 && bus.data[0] == 0, "no parameters");
	gives("probe lcd write ff80 23 0x8", 0, "sent 0200ff80 and 2 bytes");
	expect(bus.addr == 0x0200ff80 && bus.data[0] == 0x23 && bus.data[1] == 8, "16 bits");
	gives("probe lcd write 2a 000001d1", 0, "and 4 bytes");
	expect(bus.len == 4 && bus.data[3] == 0xd1, "bytes written together");
	memset(line + strlen(line), 'a', 128);
	gives(line, 0, "and 64 bytes");
	strcat(line, " 1");
	gives(line, -EINVAL, "64 at most");
	gives("probe lcd write 51 123", -EINVAL, "hexadecimal bytes");
	gives("probe lcd write 51 0x", -EINVAL, "hexadecimal bytes");
	gives("probe lcd write 51 xy", -EINVAL, "hexadecimal bytes");
	bus.fail = -ETIMEDOUT;
	gives("probe lcd write 51 ff", -ETIMEDOUT, "not written");
	gives("probe lcd fill 0 0 10 10 0", -ETIMEDOUT, "not filled");
	bus.fail = 0;
}

static void test_fill(void)
{
	bus.colour = 0xf800;
	bus.pixels = bus.wrong = 0;
	gives("probe lcd fill 0 0 410 494 f800", 0, "410x494 at 0,0 filled with f800");
	expect(bus.pixels == 410 * 494 && bus.wrong == 0, "the whole panel");
	expect(bus.y + bus.h == 494 && bus.w == 410, "its last rows");
	bus.pixels = 0;
	gives("probe lcd fill 6 8 2 1 0xf800", 0, "filled");
	expect(bus.pixels == 2 && bus.wrong == 0 && bus.x == 6 && bus.y == 8, "two pixels");
	gives("probe lcd fill 0 0 0 1 0", -EINVAL, "from 1 to 1024");
	gives("probe lcd fill 0 0 1 1 10000", -EINVAL, "from 0 to ffff");
	gives("probe lcd open 1000000", 0, "writes at 1000000 Hz");
	gives("probe lcd fill 0 0 1024 1024 0", -EFBIG, "open it with more");
}

static void test_te(void)
{
	te_every = 0;
	gives("probe lcd te 100", 0, "TE: 0 rising edges in 100 ms, level 0");
	te_every = 16;
	te_burst = 1;
	gives("probe lcd te", 0, "period 16");
	expect(strstr(out, "62.") != NULL || strstr(out, "63.") != NULL, "the rate");
	te_every = 1;
	te_burst = 200;
	gives("probe lcd te 1000", 0, "TE: 10000 rising edges");
	te_every = 0;
	gives("probe lcd te 2001", -EINVAL, "from 10 to 2000");
	expect(sys_slist_is_empty(&pins.callbacks), "a callback is left");
}

static void test_power(void)
{
	gives("probe lcd power off", 0, "supplies off, reset held");
	expect(!level(SUPPLY) && !level(IO) && !level(RESET), "the supplies off");
	expect(!(pins.driven & BIT_MASK(D3 + 1)), "the bus drives a panel without supplies");
	gives("probe lcd read da 1", -EPERM, "probe lcd power on");
	gives("probe lcd power off", 0, "supplies off");
	gives("probe lcd power on", 0, "supplies on, reset held");
	gives("probe lcd power on", 0, "supplies on, reset held");
	expect(level(SUPPLY) && level(IO) && !level(RESET), "the supplies on");
	gives("probe lcd power off", 0, "supplies off");
	expect(!level(IO), "the regulator is counted twice");
	gives("probe lcd power on", 0, "supplies on");
	gives("probe lcd power maybe", -EINVAL, "on or off");
	gives("probe lcd reset 5", -EINVAL, "or neither");
	gives("probe lcd reset 5 1001", -EINVAL, "from 1 to 1000");
	gives("probe lcd reset 5 20", 0, "reset: 5 ms low, 20 ms since");
	expect(level(RESET), "the reset");
}

int main(void)
{
	const struct device *ili = DEVICE_DT_GET(DT_NODELABEL(test_ili8688f));
	const struct device *ft = DEVICE_DT_GET(DT_NODELABEL(test_ft2308));

	k_msleep(100);
	k_timer_start(&te_timer, K_MSEC(1), K_MSEC(1));
	gives("probe lcd open", -EAGAIN, "not started yet");
	(void)device_init(ili);
	(void)device_init(ft);
	expect(level(SUPPLY) && level(IO), "the FT2308's driver leaves the supplies on");

	gives("probe lcd read da 3", -EPERM, "not open");
	gives("probe lcd te 100", -EPERM, "not open");
	gives("probe lcd open 999999", -EINVAL, "from 1000000 to 48000000");
	gives("probe lcd open 20000000", 0, "open, writes at 20000000 Hz\nsupplies on, reset held");
	expect(bus.freq == 20000000, "the clock");
	gives("probe lcd open", 0, "writes at 10000000 Hz");
	test_power();
	test_read();
	test_write();
	test_fill();
	test_te();
	gives("probe lcd close", 0, "closed");
	gives("probe lcd close", 0, "closed");
	gives("probe lcd write 51 ff", -EPERM, "not open");

	gives("probe i2c", 0, "i2c@7000: 50, 1 found");
	gives("probe i2c 5 51", 0, "5 i2c@7000:, 0 found");
	gives("probe i2c 6", -EINVAL, "from 1 to 5");
	gives("probe i2c 1 7", -EINVAL, "from 8 to 77");
	(void)run("probe lcd");
	(void)run("probe lcd nothing");
	(void)run("probe");

	/* As if its panel had been there */
	ft->state->init_res = 0;
	ft->state->initialized = true;
	gives("probe lcd open", -EBUSY, "panel@1 is in use");

	printf("%d failure(s)\n", failures);
	exit(failures ? 1 : 0);
}
