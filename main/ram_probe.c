// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * CONFIG_JANUS_RAM_TEST_PROBE: "probe", commands for a watch whose display nobody knows, over the
 * shell of a RAM image (docs/development/ram-image.md, "A display nobody knows"). They find the
 * panel's ID and try an init sequence by hand, a command at a time.
 *
 *   probe pins                         each pad's function, pull and level; only read
 *   probe chip                         the chip, its PSRAM, supplies and clocks; only read
 *   probe i2c [BUS [FIRST]]            who answers a read of a byte, on each I2C bus or on one
 *   probe lcd open [HZ]                take the panel's bus, for writes and pixels at HZ
 *   probe lcd close
 *   probe lcd power on|off
 *   probe lcd reset [LOW_MS HIGH_MS]
 *   probe lcd read CMD LEN [DUMMY]     as QSPI panels have it: 03 00 CMD 00, then the bytes
 *   probe lcd read1 3|4 CMD LEN [DUMMY]   as SPI panels with 3 or 4 wires have it
 *   probe lcd write CMD [BYTES...]     02 00 CMD 00, then the bytes
 *   probe lcd fill X Y W H RGB565
 *   probe lcd te [MS]                  the edges of the tearing effect signal
 *
 * CMD, BYTES, FIRST and RGB565 are hexadecimal, with 0x or without, all other numbers decimal.
 * BYTES may be written together, as 000001d1. A CMD over ff has 16 bits, as FocalTech's: 00 CMD.
 *
 * They run on the thread of the Bluetooth link, which the watchdog watches: each ends within some
 * 2 s, whatever the hardware does. The pins are those the board's devicetree gives its display.
 */
#include "ram_probe.h"

#include "power/latency.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/mspi.h>
#include <zephyr/drivers/mspi/devicetree.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/device_runtime.h>
#include <zephyr/pm/policy.h>
#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_string_conv.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/iterable_sections.h>

#include <errno.h>
#include <string.h>

static int number(const struct shell *sh, const char *arg, int base, unsigned long min,
		  unsigned long max, unsigned long *out)
{
	int err = 0;

	*out = shell_strtoul(arg, base, &err);
	if (err == 0 && *out >= min && *out <= max)
		return 0;
	if (base == 16)
		shell_error(sh, "%s: a hexadecimal number from %lx to %lx", arg, min, max);
	else
		shell_error(sh, "%s: a number from %lu to %lu", arg, min, max);
	return -EINVAL;
}

#if DT_HAS_CHOSEN(zephyr_display) && defined(CONFIG_MSPI)
#define LCD

#define PANEL DT_CHOSEN(zephyr_display)
#define BUS   DT_BUS(PANEL)

#define QSPI_WRITE_REG	  0x02U
#define QSPI_READ_REG	  0x03U
#define QSPI_WRITE_PIXELS 0x32U
#define CMD_CASET	  0x2aU
#define CMD_RASET	  0x2bU
#define CMD_WRITE_RAM	  0x2cU

/* The LCDC divides its 240 MHz by 255 at most */
#define HZ_MIN	   1000000UL
#define HZ_MAX	   48000000UL
#define HZ_DEFAULT 10000000UL
#define XFER_MS	   200
#define SUPPLY_MS  10
/* Lines of data, and the most bytes of one command */
#define LINES	  4U
#define READ_MAX  32U
#define WRITE_MAX 64U
/* Pixels sent at a time, and the longest a fill may take */
#define BAND	8192U
#define FILL_MS 2000U
#define TE_MS	2000U
/* A line that nobody drives may send any number of edges: no more than these are counted */
#define TE_EDGES 10000U

static const struct device *const s_bus = DEVICE_DT_GET(BUS);
static const struct mspi_dev_id s_id = MSPI_DEVICE_ID_DT(PANEL);
static struct mspi_dev_cfg s_cfg = MSPI_DEVICE_CONFIG_DT(PANEL);

static const struct gpio_dt_spec s_reset = GPIO_DT_SPEC_GET(PANEL, reset_gpios);
static const struct gpio_dt_spec s_te = GPIO_DT_SPEC_GET(PANEL, te_gpios);

#define SWITCH(node, prop, i) GPIO_DT_SPEC_GET_BY_IDX(node, prop, i),
static const struct gpio_dt_spec s_switches[] = { DT_FOREACH_PROP_ELEM(PANEL, supply_gpios,
								       SWITCH) };
/* The regulators on either side of the switches, and whether one is on for these commands */
static struct {
	const struct device *dev;
	bool held;
} s_vin = { DEVICE_DT_GET_OR_NULL(DT_PHANDLE(PANEL, vin_supply)), false },
  s_io = { DEVICE_DT_GET_OR_NULL(DT_PHANDLE(PANEL, iovcc_supply)), false };

static bool s_open, s_seen, s_powered, s_released;
static struct pm_policy_latency_request s_awake;

/* A command as the 24 bits that follow the opcode: in their middle, or 16 bits at their end */
static uint32_t address(unsigned long cmd)
{
	return cmd > 0xffU ? cmd : cmd << 8;
}

static bool ready(const struct shell *sh, bool powered)
{
	if (!s_open) {
		shell_error(sh, "not open: probe lcd open");
		return false;
	}
	if (powered && !s_powered) {
		shell_error(sh, "the supplies are off: probe lcd power on");
		return false;
	}
	return true;
}

static int transfer(uint8_t op, uint32_t addr, enum mspi_xfer_direction dir, unsigned int dummy,
		    uint8_t *buf, size_t len)
{
	bool pixels = op == QSPI_WRITE_PIXELS;
	struct mspi_xfer_packet pkt = {
		.dir = dir,
		.cmd = op,
		.address = addr,
		.num_bytes = len,
		.data_buf = buf,
	};
	struct mspi_xfer xfer = {
		.xfer_mode = pixels ? MSPI_DMA : MSPI_PIO,
		.cmd_length = 1,
		.addr_length = 3,
		.rx_dummy = dummy,
		.packets = &pkt,
		.num_packet = 1,
		.timeout = XFER_MS,
	};
	int rc;

	s_cfg.io_mode = pixels ? MSPI_IO_MODE_QUAD_1_1_4 : MSPI_IO_MODE_SINGLE;
	rc = mspi_dev_config(s_bus, &s_id, MSPI_DEVICE_CONFIG_ALL, &s_cfg);
	return rc ? rc : mspi_transceive(s_bus, &s_id, &xfer);
}

/* ---- reads, clocked by the CPU on the pins: all four lines are seen, whichever the panel uses */

#if DT_NODE_HAS_PROP(BUS, read_gpios)
#define PINS

/* The bus's read-gpios: the chip select, the clock, D0 to D3 */
enum {
	CS,
	CLK,
	D0
};

static const struct gpio_dt_spec s_pins[] = { DT_FOREACH_PROP_ELEM(BUS, read_gpios, SWITCH) };

BUILD_ASSERT(ARRAY_SIZE(s_pins) == D0 + LINES, "CS, CLK and D0 to D3");

enum framing {
	QSPI,
	SPI3,
	SPI4
};

#if DT_NODE_HAS_PROP(BUS, pinctrl_0)
PINCTRL_DT_DEFINE(BUS);

/* The pads the controller's, or let go */
static int pads(bool on)
{
	return pinctrl_apply_state(PINCTRL_DT_DEV_CONFIG_GET(BUS),
				   on ? PINCTRL_STATE_DEFAULT : PINCTRL_STATE_SLEEP);
}
#else
static int pads(bool on)
{
	ARG_UNUSED(on);
	return 0;
}
#endif

/* No pin driven as a GPIO any more, which its output enable would do behind the pad's function */
static int let_go(void)
{
	int rc = gpio_pin_configure_dt(&s_pins[CS], GPIO_INPUT | GPIO_PULL_UP);

	for (size_t i = CLK; rc == 0 && i < ARRAY_SIZE(s_pins); i++)
		rc = gpio_pin_configure_dt(&s_pins[i], GPIO_INPUT);
	return rc;
}

static void set(unsigned int pin, int value)
{
	(void)gpio_pin_set_dt(&s_pins[pin], value);
}

/* The word's bits on D0, which is let go while the clock of the last one is still high: a panel may
 * answer on D0 from the clock's fall on */
static int clock_out(uint32_t word, int bits, gpio_flags_t pull)
{
	int rc = 0;

	for (int i = bits - 1; i >= 0; i--) {
		set(D0, (word >> i) & 1U);
		k_busy_wait(1);
		set(CLK, 1);
		k_busy_wait(1);
		if (i == 0)
			rc = gpio_pin_configure_dt(&s_pins[D0], GPIO_INPUT | pull);
		set(CLK, 0);
	}
	return rc;
}

static void clock_in(uint8_t in[LINES])
{
	k_busy_wait(1);
	set(CLK, 1);
	k_busy_wait(1);
	for (unsigned int l = 0; in != NULL && l < LINES; l++)
		in[l] = (uint8_t)(in[l] << 1) | (gpio_pin_get_dt(&s_pins[D0 + l]) > 0);
	set(CLK, 0);
}

static int read_pins(enum framing framing, uint32_t word, int bits, unsigned int dummy, size_t len,
		     gpio_flags_t pull, uint8_t in[][LINES])
{
	int rc = gpio_pin_configure_dt(&s_pins[CS], GPIO_OUTPUT_INACTIVE), end;

	rc = rc ? rc : gpio_pin_configure_dt(&s_pins[CLK], GPIO_OUTPUT_INACTIVE);
	rc = rc ? rc : gpio_pin_configure_dt(&s_pins[D0], GPIO_OUTPUT_INACTIVE);
	for (unsigned int l = 1; rc == 0 && l < LINES; l++)
		rc = gpio_pin_configure_dt(&s_pins[D0 + l], l == 1 && framing == SPI4 ?
								    GPIO_OUTPUT_INACTIVE :
								    GPIO_INPUT | pull);
	if (rc == 0) {
		set(CS, 1);
		k_busy_wait(1);
		rc = clock_out(word, bits, pull);
		/* D1 is D/C: low with the command, high with the data */
		if (framing == SPI4)
			set(D0 + 1, 1);
		for (unsigned int i = 0; i < dummy; i++)
			clock_in(NULL);
		for (size_t i = 0; i < len; i++) {
			memset(in[i], 0, LINES);
			for (int b = 0; b < 8; b++)
				clock_in(in[i]);
		}
		k_busy_wait(1);
		set(CS, 0);
		k_busy_wait(10);
	}
	end = let_go();
	rc = rc ? rc : end;
	end = pads(true);
	return rc ? rc : end;
}

/* What a line said with a pull-up and then with a pull-down: nobody drives one that follows them */
static const char *verdict(uint8_t up[][LINES], uint8_t down[][LINES], size_t len, unsigned int l)
{
	bool floats = true, same = true, low = true, high = true;

	for (size_t i = 0; i < len; i++) {
		floats &= up[i][l] == 0xff && down[i][l] == 0;
		same &= up[i][l] == down[i][l];
		low &= up[i][l] == 0;
		high &= up[i][l] == 0xff;
	}
	if (floats)
		return "floats";
	if (!same)
		return "differs";
	return low ? "held low" : high ? "held high" : "answers";
}

static int show_read(const struct shell *sh, enum framing framing, uint32_t word, int bits,
		     unsigned int dummy, size_t len)
{
	static uint8_t up[READ_MAX][LINES], down[READ_MAX][LINES];
	int rc = read_pins(framing, word, bits, dummy, len, GPIO_PULL_UP, up);

	rc = rc ? rc : read_pins(framing, word, bits, dummy, len, GPIO_PULL_DOWN, down);
	if (rc) {
		shell_error(sh, "not read (%d)", rc);
		return rc;
	}
	shell_print(sh, "sent %0*x, %u dummy; read with pull-up, pull-down", (bits + 3) / 4, word,
		    dummy);
	for (unsigned int l = 0; l < LINES; l++) {
		if (framing == SPI4 && l == 1)
			continue;
		shell_fprintf_normal(sh, "D%u", l);
		for (size_t i = 0; i < len; i++)
			shell_fprintf_normal(sh, " %02x", up[i][l]);
		shell_fprintf_normal(sh, ",");
		for (size_t i = 0; i < len; i++)
			shell_fprintf_normal(sh, " %02x", down[i][l]);
		shell_print(sh, ": %s", verdict(up, down, len, l));
	}
	return 0;
}

static int cmd_read(const struct shell *sh, size_t argc, char **argv)
{
	unsigned long cmd, len, dummy = 0;
	int rc = number(sh, argv[1], 16, 0, 0xffff, &cmd);

	rc = rc ? rc : number(sh, argv[2], 10, 1, READ_MAX, &len);
	if (rc == 0 && argc > 3)
		rc = number(sh, argv[3], 10, 0, 32, &dummy);
	if (rc)
		return rc;
	if (!ready(sh, true))
		return -EPERM;
	return show_read(sh, QSPI, (QSPI_READ_REG << 24) | address(cmd), 32, dummy, len);
}

static int cmd_read1(const struct shell *sh, size_t argc, char **argv)
{
	unsigned long wires, cmd, len, dummy = 0;
	int rc = number(sh, argv[1], 10, 3, 4, &wires);

	rc = rc ? rc : number(sh, argv[2], 16, 0, 0xff, &cmd);
	rc = rc ? rc : number(sh, argv[3], 10, 1, READ_MAX, &len);
	if (rc == 0 && argc > 4)
		rc = number(sh, argv[4], 10, 0, 32, &dummy);
	if (rc)
		return rc;
	if (!ready(sh, true))
		return -EPERM;
	/* With three wires D/C is a ninth bit before the eight: 0, a command */
	return show_read(sh, wires == 3 ? SPI3 : SPI4, cmd, wires == 3 ? 9 : 8, dummy, len);
}

#else /* !DT_NODE_HAS_PROP(BUS, read_gpios) */

static int pads(bool on)
{
	ARG_UNUSED(on);
	return 0;
}

static int let_go(void)
{
	return 0;
}

static int cmd_read(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_error(sh, "the bus has no read-gpios");
	return -ENOTSUP;
}

#define cmd_read1 cmd_read
#endif

/* ---- the supplies and the reset */

static int rail(const struct shell *sh, const struct device *dev, bool *held, bool on)
{
	int rc = 0;

	if (!IS_ENABLED(CONFIG_REGULATOR) || dev == NULL)
		return 0;
	if (!device_is_ready(dev))
		return -ENODEV;
	if (*held != on)
		rc = on ? regulator_enable(dev) : regulator_disable(dev);
	if (rc == 0)
		*held = on;
	if (rc == 0 && !on && regulator_is_enabled(dev))
		shell_print(sh, "%s stays on, for another device", dev->name);
	return rc;
}

/* The switches between the two regulators, one at a time */
static int switches(bool on)
{
	int rc = 0;

	for (size_t i = 0; rc == 0 && i < ARRAY_SIZE(s_switches); i++) {
		if (!gpio_is_ready_dt(&s_switches[i]))
			return -ENODEV;
		rc = gpio_pin_configure_dt(&s_switches[i],
					   on ? GPIO_OUTPUT_ACTIVE : GPIO_OUTPUT_INACTIVE);
		k_msleep(SUPPLY_MS);
	}
	return rc;
}

/* In the order of the panels' drivers, the reset held meanwhile. Off, no pin drives the panel */
static int supply(const struct shell *sh, bool on)
{
	int rc = gpio_pin_configure_dt(&s_reset, GPIO_OUTPUT_ACTIVE);

	s_released = false;
	if (on) {
		rc = rc ? rc : rail(sh, s_vin.dev, &s_vin.held, true);
		rc = rc ? rc : switches(true);
		rc = rc ? rc : rail(sh, s_io.dev, &s_io.held, true);
		k_msleep(SUPPLY_MS);
		rc = rc ? rc : pads(true);
	} else {
		rc = rc ? rc : let_go();
		rc = rc ? rc : pads(false);
		rc = rc ? rc : switches(false);
		rc = rc ? rc : rail(sh, s_io.dev, &s_io.held, false);
		rc = rc ? rc : rail(sh, s_vin.dev, &s_vin.held, false);
	}
	if (rc == 0)
		s_powered = on;
	return rc;
}

static void state(const struct shell *sh)
{
	shell_print(sh, "supplies %s, reset %s", s_powered ? "on" : "off",
		    s_released ? "released" : "held");
}

static int cmd_power(const struct shell *sh, size_t argc, char **argv)
{
	bool on = !strcmp(argv[1], "on");
	int rc;

	ARG_UNUSED(argc);
	if (!on && strcmp(argv[1], "off") != 0) {
		shell_error(sh, "on or off");
		return -EINVAL;
	}
	if (!ready(sh, false))
		return -EPERM;
	rc = supply(sh, on);
	if (rc)
		shell_error(sh, "not switched (%d)", rc);
	state(sh);
	return rc;
}

static int cmd_reset(const struct shell *sh, size_t argc, char **argv)
{
	unsigned long low = 10, high = 120;
	int rc = 0;

	if (argc == 2) {
		shell_error(sh, "LOW_MS and HIGH_MS, or neither");
		return -EINVAL;
	}
	if (argc > 2) {
		rc = number(sh, argv[1], 10, 1, 1000, &low);
		rc = rc ? rc : number(sh, argv[2], 10, 1, 1000, &high);
	}
	if (rc)
		return rc;
	if (!ready(sh, true))
		return -EPERM;
	rc = gpio_pin_configure_dt(&s_reset, GPIO_OUTPUT_INACTIVE);
	k_msleep(10);
	rc = rc ? rc : gpio_pin_set_dt(&s_reset, 1);
	k_msleep((int32_t)low);
	rc = rc ? rc : gpio_pin_set_dt(&s_reset, 0);
	k_msleep((int32_t)high);
	if (rc) {
		shell_error(sh, "not reset (%d)", rc);
		return rc;
	}
	s_released = true;
	shell_print(sh, "reset: %lu ms low, %lu ms since", low, high);
	return 0;
}

/* ---- the bus */

/* Whether the bus is nobody's: each display's driver was started, and none found its panel */
static int nobody(const struct shell *sh)
{
	if (!device_is_ready(s_bus) || !gpio_is_ready_dt(&s_reset) || !gpio_is_ready_dt(&s_te)) {
		shell_error(sh, "the bus or its pins did not start");
		return -ENODEV;
	}
	STRUCT_SECTION_FOREACH(device, dev) {
		if (!DEVICE_API_IS(display, dev))
			continue;
		if (device_is_ready(dev)) {
			shell_error(sh, "%s is in use", dev->name);
			return -EBUSY;
		}
		/* A device whose init failed stays uninitialized, with the error kept */
		if (dev->state->init_res == 0) {
			shell_error(sh, "%s is not started yet", dev->name);
			return -EAGAIN;
		}
	}
	return 0;
}

static int cmd_open(const struct shell *sh, size_t argc, char **argv)
{
	unsigned long hz = HZ_DEFAULT;
	int rc = argc > 1 ? number(sh, argv[1], 10, HZ_MIN, HZ_MAX, &hz) : 0;

	rc = rc ? rc : nobody(sh);
	if (rc)
		return rc;
	s_cfg.freq = hz;
	s_cfg.data_rate = MSPI_DATA_RATE_SINGLE;
	rc = mspi_dev_config(s_bus, &s_id, MSPI_DEVICE_CONFIG_ALL, &s_cfg);
	if (rc) {
		shell_error(sh, "the bus refuses (%d)", rc);
		return rc;
	}
	if (!s_seen) {
		s_seen = true;
		/* The FT2308's driver leaves the supplies on when it does not find its IC, so they
		 * are these commands' to switch off. The ILI8688F's switches them off itself */
#if DT_HAS_COMPAT_STATUS_OKAY(focaltech_ft2308)
		s_powered = s_vin.held = s_io.held = true;
#endif
	}
	/* The CPU and the bus keep their clock, and nothing sleeps */
	if (!s_open)
		pm_policy_latency_request_add(&s_awake, POWER_DISPLAY_LATENCY_US);
	s_open = true;
	shell_print(sh, "open, writes at %lu Hz", hz);
	state(sh);
	return 0;
}

static int cmd_close(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (s_open)
		pm_policy_latency_request_remove(&s_awake);
	s_open = false;
	shell_print(sh, "closed, the panel stays as it is");
	state(sh);
	return 0;
}

/* The bytes of an argument, one of one or two digits or any number of two: how many, or -EINVAL */
static int bytes(const char *arg, uint8_t *to, size_t room)
{
	size_t len;

	if (arg[0] == '0' && (arg[1] == 'x' || arg[1] == 'X'))
		arg += 2;
	len = strlen(arg);
	if (len == 0 || (len > 2 && len % 2 != 0) || (len + 1) / 2 > room)
		return -EINVAL;
	/* hex2bin() takes an odd number of digits as if a 0 stood before them */
	return hex2bin(arg, len, to, room) == (len + 1) / 2 ? (int)((len + 1) / 2) : -EINVAL;
}

static int cmd_write(const struct shell *sh, size_t argc, char **argv)
{
	static uint8_t data[WRITE_MAX];
	unsigned long cmd;
	size_t len = 0;
	int rc = number(sh, argv[1], 16, 0, 0xffff, &cmd);

	if (rc)
		return rc;
	for (size_t i = 2; i < argc; i++) {
		rc = bytes(argv[i], &data[len], sizeof(data) - len);
		if (rc < 0) {
			shell_error(sh, "%s: hexadecimal bytes, %u at most", argv[i], WRITE_MAX);
			return rc;
		}
		len += (size_t)rc;
	}
	if (!ready(sh, true))
		return -EPERM;
	/* A command without parameters goes with one 0 byte, as the panels' drivers send it */
	if (len == 0)
		data[0] = 0;
	rc = transfer(QSPI_WRITE_REG, address(cmd), MSPI_TX, 0, data, MAX(len, 1U));
	if (rc)
		shell_error(sh, "not written (%d)", rc);
	else
		shell_print(sh, "sent %02x%06x and %u bytes", QSPI_WRITE_REG, address(cmd),
			    (unsigned int)MAX(len, 1U));
	return rc;
}

static int window(uint8_t cmd, unsigned long from, unsigned long size)
{
	uint8_t at[4];

	sys_put_be16((uint16_t)from, &at[0]);
	sys_put_be16((uint16_t)(from + size - 1), &at[2]);
	return transfer(QSPI_WRITE_REG, address(cmd), MSPI_TX, 0, at, sizeof(at));
}

/* In bands of even rows, each with a window of its own, as the panels' drivers send strips */
static int fill(const unsigned long at[2], const unsigned long size[2], uint16_t colour)
{
	static uint16_t band[BAND] __aligned(32);
	unsigned long rows = MAX(BAND / size[0] & ~1UL, 1UL);
	int rc = window(CMD_CASET, at[0], size[0]);

	for (size_t i = 0; i < BAND; i++)
		band[i] = colour;
	for (unsigned long y = 0; rc == 0 && y < size[1]; y += rows) {
		unsigned long h = MIN(rows, size[1] - y);

		rc = window(CMD_RASET, at[1] + y, h);
		rc = rc ? rc :
			  transfer(QSPI_WRITE_PIXELS, address(CMD_WRITE_RAM), MSPI_TX, 0,
				   (uint8_t *)band, size[0] * h * sizeof(band[0]));
	}
	return rc;
}

static int cmd_fill(const struct shell *sh, size_t argc, char **argv)
{
	unsigned long at[2], size[2], colour, ms;
	int rc = 0;

	ARG_UNUSED(argc);
	for (size_t i = 0; rc == 0 && i < 2; i++) {
		rc = number(sh, argv[1 + i], 10, 0, 1023, &at[i]);
		rc = rc ? rc : number(sh, argv[3 + i], 10, 1, 1024, &size[i]);
	}
	rc = rc ? rc : number(sh, argv[5], 16, 0, 0xffff, &colour);
	if (rc)
		return rc;
	if (!ready(sh, true))
		return -EPERM;
	/* Two clocks a byte */
	ms = size[0] * size[1] * 4U / (s_cfg.freq / 1000U);
	if (ms > FILL_MS) {
		shell_error(sh, "%lu ms at %u Hz: open it with more", ms, s_cfg.freq);
		return -EFBIG;
	}
	rc = fill(at, size, (uint16_t)colour);
	if (rc)
		shell_error(sh, "not filled (%d)", rc);
	else
		shell_print(sh, "%lux%lu at %lu,%lu filled with %04lx", size[0], size[1], at[0],
			    at[1], colour);
	return rc;
}

/* ---- the tearing effect signal */

static struct {
	struct gpio_callback cb;
	uint32_t edges, first, last, min, max;
} s_edges;

static void te_edge(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	uint32_t now = k_cycle_get_32(), since = now - s_edges.last;

	ARG_UNUSED(port);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	if (s_edges.edges == 0) {
		s_edges.first = now;
	} else {
		s_edges.min = MIN(s_edges.min, since);
		s_edges.max = MAX(s_edges.max, since);
	}
	s_edges.last = now;
	if (++s_edges.edges >= TE_EDGES)
		(void)gpio_pin_interrupt_configure_dt(&s_te, GPIO_INT_DISABLE);
}

static int cmd_te(const struct shell *sh, size_t argc, char **argv)
{
	unsigned long ms = 1000;
	uint32_t mean;
	int rc = argc > 1 ? number(sh, argv[1], 10, 10, TE_MS, &ms) : 0, end;

	if (rc)
		return rc;
	if (!ready(sh, false))
		return -EPERM;
	s_edges.edges = s_edges.max = 0;
	s_edges.min = UINT32_MAX;
	/* Pulled down, so that a line nobody drives stays still */
	rc = gpio_pin_configure_dt(&s_te, GPIO_INPUT | GPIO_PULL_DOWN);
	gpio_init_callback(&s_edges.cb, te_edge, BIT(s_te.pin));
	rc = rc ? rc : gpio_add_callback_dt(&s_te, &s_edges.cb);
	if (rc == 0) {
		rc = gpio_pin_interrupt_configure_dt(&s_te, GPIO_INT_EDGE_RISING);
		/* An edge of before, which the port may have kept, is not one of these */
		k_busy_wait(20);
		s_edges.edges = 0;
		if (rc == 0)
			k_msleep((int32_t)ms);
		end = gpio_pin_interrupt_configure_dt(&s_te, GPIO_INT_DISABLE);
		rc = rc ? rc : end;
		(void)gpio_remove_callback_dt(&s_te, &s_edges.cb);
	}
	if (rc) {
		shell_error(sh, "not counted (%d)", rc);
		return rc;
	}
	shell_print(sh, "TE: %u rising edges in %lu ms, level %d", s_edges.edges, ms,
		    gpio_pin_get_dt(&s_te));
	if (s_edges.edges >= TE_EDGES)
		shell_print(sh, "no more are counted: noise, or not a TE");
	if (s_edges.edges < 2)
		return 0;
	mean = k_cyc_to_us_near32((s_edges.last - s_edges.first) / (s_edges.edges - 1));
	shell_print(sh, "period %u us, %u to %u us, %u.%u Hz", mean,
		    k_cyc_to_us_near32(s_edges.min), k_cyc_to_us_near32(s_edges.max),
		    10000000U / MAX(mean, 1U) / 10U, 10000000U / MAX(mean, 1U) % 10U);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(
	lcd_cmds,
	SHELL_CMD_ARG(open, NULL, "[HZ]: take the bus, writes at HZ (10000000)", cmd_open, 1, 1),
	SHELL_CMD_ARG(close, NULL, "Give the bus back", cmd_close, 1, 0),
	SHELL_CMD_ARG(power, NULL, "on|off: the supplies, with the reset held", cmd_power, 2, 0),
	SHELL_CMD_ARG(reset, NULL, "[LOW_MS HIGH_MS]: a reset (10 120)", cmd_reset, 1, 2),
	SHELL_CMD_ARG(read, NULL, "CMD LEN [DUMMY]: a register, QSPI", cmd_read, 3, 1),
	SHELL_CMD_ARG(read1, NULL, "3|4 CMD LEN [DUMMY]: a register, SPI of 3 or 4 wires",
		      cmd_read1, 4, 1),
	SHELL_CMD_ARG(write, NULL, "CMD [BYTES...]: a register, QSPI", cmd_write, 2, 16),
	SHELL_CMD_ARG(fill, NULL, "X Y W H RGB565: one colour", cmd_fill, 6, 0),
	SHELL_CMD_ARG(te, NULL, "[MS]: count the TE's edges (1000)", cmd_te, 1, 1),
	SHELL_SUBCMD_SET_END);
#define LCD_CMDS (&lcd_cmds)
#else
#define LCD_CMDS NULL
#endif /* DT_HAS_CHOSEN(zephyr_display) && defined(CONFIG_MSPI) */

/* Without a command of its own, or with one there is not */
static int cmd_lcd(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
#ifdef LCD
	shell_help(sh);
	return -EINVAL;
#else
	shell_error(sh, "the board has no panel on an MSPI bus");
	return -ENODEV;
#endif
}

/* ---- I2C */

#ifdef CONFIG_I2C
#define I2C_FIRST 0x08
#define I2C_LAST  0x77
/* For all buses together: an address may take the driver up to some 60 ms on a bus that is stuck */
#define I2C_MS 2400

/* Read only, unlike "i2c scan", which writes, to the charger's 0x07 as well */
static void scan(const struct shell *sh, const struct device *bus, uint16_t first, int64_t until)
{
	unsigned int found = 0;
	int rc = pm_device_runtime_get(bus);

	if (rc < 0) {
		shell_print(sh, " asleep (%d)", rc);
		return;
	}
	for (uint16_t a = first; a <= I2C_LAST; a++) {
		uint8_t byte;

		if (k_uptime_get() >= until) {
			shell_fprintf_normal(sh, " no time left at %02x", a);
			break;
		}
		rc = i2c_read(bus, &byte, sizeof(byte), a);
		if (rc == 0) {
			shell_fprintf_normal(sh, " %02x", a);
			found++;
		} else if (rc == -EBUSY || rc == -EHOSTDOWN) {
			shell_fprintf_normal(sh, " busy or asleep at %02x (%d)", a, rc);
			break;
		}
	}
	shell_print(sh, ", %u found", found);
	(void)pm_device_runtime_put(bus);
}

static int cmd_i2c(const struct shell *sh, size_t argc, char **argv)
{
	unsigned long only = 0, first = I2C_FIRST, buses = 0, n = 0;
	int rc = 0;

	STRUCT_SECTION_FOREACH(device, dev)
		buses += DEVICE_API_IS(i2c, dev);
	if (argc > 1)
		rc = number(sh, argv[1], 10, 1, buses, &only);
	if (rc == 0 && argc > 2)
		rc = number(sh, argv[2], 16, I2C_FIRST, I2C_LAST, &first);
	if (rc)
		return rc;
	STRUCT_SECTION_FOREACH(device, dev) {
		if (!DEVICE_API_IS(i2c, dev) || (++n != only && only != 0))
			continue;
		shell_fprintf_normal(sh, "%lu %s:", n, dev->name);
		if (device_is_ready(dev))
			scan(sh, dev, (uint16_t)first,
			     k_uptime_get() + I2C_MS / (only ? 1U : buses));
		else
			shell_print(sh, " not started");
	}
	return 0;
}
#endif

/* clang-format off */
SHELL_STATIC_SUBCMD_SET_CREATE(probe_cmds,
	SHELL_CMD(lcd, LCD_CMDS, "The panel's bus, by hand", cmd_lcd),
	IF_ENABLED(CONFIG_SOC_SERIES_SF32LB52X, (
	SHELL_CMD_ARG(pins, NULL, "Each pad, only read", probe_pins, 1, 0),
	SHELL_CMD_ARG(chip, NULL, "The chip, its PSRAM, supplies and clocks, only read",
		      probe_chip, 1, 0),
	))
	IF_ENABLED(CONFIG_I2C, (
	SHELL_CMD_ARG(i2c, NULL, "[BUS [FIRST]]: who answers a read on the I2C buses",
		      cmd_i2c, 1, 2),
	))
	SHELL_SUBCMD_SET_END);
/* clang-format on */

SHELL_CMD_REGISTER(probe, &probe_cmds, "What is in a watch nobody knows", NULL);
