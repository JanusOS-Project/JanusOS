// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * FocalTech FT2308, a QSPI AMOLED driver IC, on an MSPI bus, as some of the HK10's 410x494
 * panels have it: its settings and init sequence differ from SiFli's SDK's ft2308.c in C083, C099
 * and 9600 and have no C082 or C098; its pixels go
 * at double data rate (mspi-data-rate = "MSPI_DATA_RATE_S_S_D"), for which B181 is set.
 *
 * Over QSPI every command goes as an opcode and a 24-bit address on one line: 0x02 to write
 * registers, 0x03 to read them, then 0x00 and the command, of 16 bits here, its second byte a
 * parameter page, 0 for the standard commands; pixels go with 0x32 and the Write RAM command,
 * on four lines. A command without parameters goes with one 0 byte, as SiFli's SDK sends it.
 * The IC is recognised by its ID before anything else is sent to it, so that a board whose
 * panel may have another IC can list both and use the one whose driver
 * comes up.
 *
 * Pixels are RGB565 as the CPU stores them; the IC takes each one most significant byte first,
 * which the bus does with mspi-endian = "MSPI_BIG_ENDIAN". A write waits for the IC's tearing
 * effect signal (te-gpios), if given, once its display is on, and goes on without it if it
 * does not come.
 */

#define DT_DRV_COMPAT focaltech_ft2308

#include "janus/drivers/panel_raw.h"

#include "fill.h"
#include "te.h"
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/mspi.h>
#include <zephyr/drivers/mspi/devicetree.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

#include <string.h>

LOG_MODULE_REGISTER(display_ft2308, CONFIG_DISPLAY_LOG_LEVEL);

#define QSPI_WRITE_REG	  0x02U
#define QSPI_READ_REG	  0x03U
#define QSPI_WRITE_PIXELS 0x32U

#define CMD_SLEEP_OUT	0x1100U
#define CMD_DISPLAY_OFF 0x2800U
#define CMD_DISPLAY_ON	0x2900U
#define CMD_CASET	0x2a00U
#define CMD_RASET	0x2b00U
#define CMD_WRITE_RAM	0x2c00U
#define CMD_BRIGHTNESS	0x5100U
#define CMD_POWER_MODE	0x0a00U
#define CMD_SIGNAL_MODE 0x0e00U
#define CMD_ID1		0xda00U

/* The IC's ID, as DA, DB and DC read */
static const uint8_t ft2308_id[3] = { 0x40, 0x00, 0x00 };

/* Registers are written at the pixels' 40 MHz, read at 2 MHz */
#define CMD_FREQ  40000000U
#define READ_FREQ 2000000U

/* How long the supplies take to come up once switched on: SiFli's SDK waits 500 us */
#define POWER_ON_MS 10
/* A frame is about 17 ms at 60 Hz: a TE later than this does not come */
#define TE_TIMEOUT_MS 50
/* A full screen goes out in about 17 ms at 48 MHz */
#define XFER_TIMEOUT_MS 200
/* Rows of black the IC's memory is cleared with at a time, a multiple of the alignment */
#define BLACK_ROWS 38

struct init_cmd {
	uint16_t cmd;
	uint8_t len;
	uint8_t data[4];
	uint8_t delay_ms;
};

/* The watch's own firmware's sequence */
static const struct init_cmd ft2308_init_cmds[] = {
	{ 0xff00, 3, { 0x23, 0x08, 0x01 } }, /* into the vendor's command pages */
	{ 0xff80, 2, { 0x23, 0x08 } },
	{ 0xf381, 1, { 0x39 } },
	{ 0xc990, 1, { 0x00 } },
	{ 0xc083, 1, { 0x06 } },
	{ 0xc099, 1, { 0x06 } },
	{ 0x9600, 1, { 0x00 } },
	{ 0xb181, 1, { 0x81 } }, /* double data rate */
	{ 0xff80, 2, { 0x00, 0x00 } }, /* out of them */
	{ 0xff00, 2, { 0x00, 0x00 } },
	{ 0x3a00, 1, { 0x55 } }, /* RGB565 */
	{ 0x3500, 1, { 0x00 } }, /* tearing effect on */
	{ CMD_SLEEP_OUT, 0, { 0 }, 60 },
};

struct ft2308_config {
	const struct device *bus;
	struct mspi_dev_id dev_id;
	struct mspi_dev_cfg dev_cfg;
	const struct device *vin;
	const struct device *iovcc;
	const struct gpio_dt_spec *supplies;
	size_t supply_count;
	struct gpio_dt_spec reset;
	struct gpio_dt_spec te;
	uint16_t width;
	uint16_t height;
	uint16_t align;
	uint8_t brightness;
	/* A band of black pixels, BLACK_ROWS of the panel's width, to clear its memory with */
	uint16_t *black;
};

struct ft2308_data {
	struct mspi_dev_cfg dev_cfg;
	struct k_mutex lock;
	struct k_sem te;
	struct gpio_callback te_cb;
	bool on;
	uint8_t brightness;
	struct panel_fill fill;
	/* The TE did not come once: writes no longer wait for it */
	bool no_te;
};

/* The bus set up for this IC at freq, for one transfer or a few under the lock */
static int bus_acquire(const struct device *dev, uint32_t freq)
{
	const struct ft2308_config *config = dev->config;
	struct ft2308_data *data = dev->data;

	data->dev_cfg.freq = freq;
	return mspi_dev_config(config->bus, &config->dev_id, MSPI_DEVICE_CONFIG_ALL,
			       &data->dev_cfg);
}

/* len bytes to the register at addr, the 24 bits sent after QSPI_WRITE_REG */
static int write_regs(const struct device *dev, uint32_t addr, const uint8_t *buf, size_t len)
{
	static const uint8_t pad;
	const struct ft2308_config *config = dev->config;
	struct mspi_xfer_packet pkt = {
		.dir = MSPI_TX,
		.cmd = QSPI_WRITE_REG,
		.address = addr,
		.num_bytes = len,
		.data_buf = (uint8_t *)buf,
	};
	struct mspi_xfer xfer = {
		.xfer_mode = MSPI_PIO,
		.cmd_length = 1,
		.addr_length = 3,
		.packets = &pkt,
		.num_packet = 1,
		.timeout = XFER_TIMEOUT_MS,
	};
	struct ft2308_data *data = dev->data;
	int rc;

	if (len == 0) {
		pkt.num_bytes = 1;
		pkt.data_buf = (uint8_t *)&pad;
	}
	data->dev_cfg.io_mode = MSPI_IO_MODE_SINGLE;
	rc = bus_acquire(dev, CMD_FREQ);
	return rc ? rc : mspi_transceive(config->bus, &config->dev_id, &xfer);
}

static int write_cmd(const struct device *dev, uint16_t cmd, const uint8_t *buf, size_t len)
{
	return write_regs(dev, cmd, buf, len);
}

/* len bytes of the register at addr, the 24 bits sent after QSPI_READ_REG */
static int read_regs(const struct device *dev, uint32_t addr, uint8_t *buf, size_t len)
{
	const struct ft2308_config *config = dev->config;
	struct ft2308_data *data = dev->data;
	struct mspi_xfer_packet pkt = {
		.dir = MSPI_RX,
		.cmd = QSPI_READ_REG,
		.address = addr,
		.num_bytes = len,
		.data_buf = buf,
	};
	struct mspi_xfer xfer = {
		.xfer_mode = MSPI_PIO,
		.cmd_length = 1,
		.addr_length = 3,
		.packets = &pkt,
		.num_packet = 1,
		.timeout = XFER_TIMEOUT_MS,
	};
	int rc;

	data->dev_cfg.io_mode = MSPI_IO_MODE_SINGLE;
	rc = bus_acquire(dev, READ_FREQ);
	return rc ? rc : mspi_transceive(config->bus, &config->dev_id, &xfer);
}

static int read_cmd(const struct device *dev, uint16_t cmd, uint8_t *val)
{
	return read_regs(dev, cmd, val, 1);
}

int ft2308_raw(const struct device *dev, bool read, uint32_t addr, uint8_t *buf, size_t len)
{
	struct ft2308_data *data = dev->data;
	int rc;

	/* The lock is set up as the driver's init starts, which a deferred device has not yet */
	if (!dev->state->initialized)
		return -EAGAIN;
	k_mutex_lock(&data->lock, K_FOREVER);
	rc = read ? read_regs(dev, addr, buf, len) : write_regs(dev, addr, buf, len);
	k_mutex_unlock(&data->lock);
	return rc;
}

static int set_window(const struct device *dev, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
	uint8_t col[4], row[4];
	int rc;

	sys_put_be16(x0, &col[0]);
	sys_put_be16(x1, &col[2]);
	sys_put_be16(y0, &row[0]);
	sys_put_be16(y1, &row[2]);
	rc = write_cmd(dev, CMD_CASET, col, sizeof(col));
	return rc ? rc : write_cmd(dev, CMD_RASET, row, sizeof(row));
}

/*
 * The next TE, once the display is on and as long as none has failed to come; the IC sends
 * none with its display off
 */
static void wait_te(const struct device *dev)
{
	const struct ft2308_config *config = dev->config;
	struct ft2308_data *data = dev->data;

	if (config->te.port == NULL || !data->on || data->no_te)
		return;
	if (panel_next_te(&config->te, &data->te, K_MSEC(TE_TIMEOUT_MS))) {
		LOG_WRN("TE unavailable, continuing without frame sync");
		data->no_te = true;
	}
}

/* An area of w by h pixels, rows one after the other; with the lock held */
static int write_area(const struct device *dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
		      const void *buf)
{
	const struct ft2308_config *config = dev->config;
	struct ft2308_data *data = dev->data;
	struct mspi_xfer_packet pkt = {
		.dir = MSPI_TX,
		.cmd = QSPI_WRITE_PIXELS,
		.address = CMD_WRITE_RAM,
		.num_bytes = (uint32_t)w * h * 2U,
		.data_buf = (uint8_t *)buf,
	};
	struct mspi_xfer xfer = {
		.xfer_mode = MSPI_DMA,
		.cmd_length = 1,
		.addr_length = 3,
		.packets = &pkt,
		.num_packet = 1,
		.timeout = XFER_TIMEOUT_MS,
	};
	int rc;

	rc = set_window(dev, x, y, x + w - 1, y + h - 1);
	if (rc)
		return rc;
	data->dev_cfg.io_mode = MSPI_IO_MODE_QUAD_1_1_4;
	rc = bus_acquire(dev, config->dev_cfg.freq);
	if (rc)
		return rc;
	wait_te(dev);
	return mspi_transceive(config->bus, &config->dev_id, &xfer);
}

static int ft2308_write(const struct device *dev, const uint16_t x, const uint16_t y,
			const struct display_buffer_descriptor *desc, const void *buf)
{
	const struct ft2308_config *config = dev->config;
	struct ft2308_data *data = dev->data;
	int rc;

	if (desc->width == 0 || desc->height == 0 || x + desc->width > config->width ||
	    y + desc->height > config->height || desc->pitch != desc->width ||
	    desc->buf_size < (size_t)desc->width * desc->height * 2U)
		return -EINVAL;
	if (x % config->align || y % config->align || desc->width % config->align ||
	    desc->height % config->align) {
		LOG_ERR("area %u,%u %ux%u is not on %u pixels", x, y, desc->width, desc->height,
			config->align);
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	rc = write_area(dev, x, y, desc->width, desc->height, buf);
	if (!data->on && !rc)
		panel_fill_add(&data->fill, config->width, y, desc->width, desc->height);
	k_mutex_unlock(&data->lock);
	return rc;
}

static int ft2308_blanking_on(const struct device *dev)
{
	const struct ft2308_config *config = dev->config;
	struct ft2308_data *data = dev->data;
	int rc;

	k_mutex_lock(&data->lock, K_FOREVER);
	rc = write_cmd(dev, CMD_DISPLAY_OFF, NULL, 0);
	if (rc == 0) {
		data->on = false;
		data->fill.rows = 0;
		/* No TE comes with the display off: nothing to be told of */
		if (config->te.port != NULL)
			(void)gpio_pin_interrupt_configure_dt(&config->te, GPIO_INT_DISABLE);
	}
	k_mutex_unlock(&data->lock);
	return rc;
}

/*
 * Keep the panel dark until all its pixels are known. A frame written while blanked,
 * in one write or in strips, already initialized the RAM. Otherwise clear it before
 * enabling the AMOLED to avoid excessive current from random pixels after reset.
 */
static int ft2308_blanking_off(const struct device *dev)
{
	const struct ft2308_config *config = dev->config;
	struct ft2308_data *data = dev->data;
	int rc = 0;

	k_mutex_lock(&data->lock, K_FOREVER);
	if (!data->on) {
		if (!panel_fill_whole(&data->fill, config->height)) {
			for (uint16_t y = 0; y < config->height && rc == 0; y += BLACK_ROWS)
				rc = write_area(dev, 0, y, config->width,
						MIN(BLACK_ROWS, config->height - y), config->black);
		}
		if (rc == 0)
			rc = write_cmd(dev, CMD_DISPLAY_ON, NULL, 0);
		if (rc == 0) {
			k_msleep(10);
			rc = write_cmd(dev, CMD_BRIGHTNESS, &data->brightness, 1);
			data->on = !rc;
		}
		if (rc)
			LOG_ERR("display not turned on (%d)", rc);
	}
	k_mutex_unlock(&data->lock);
	return rc;
}

static int ft2308_set_brightness(const struct device *dev, const uint8_t brightness)
{
	struct ft2308_data *data = dev->data;
	int rc;

	k_mutex_lock(&data->lock, K_FOREVER);
	/* Carry requests made while blank across panel power loss. */
	rc = data->on ? write_cmd(dev, CMD_BRIGHTNESS, &brightness, 1) : 0;
	if (!rc)
		data->brightness = brightness;
	k_mutex_unlock(&data->lock);
	return rc;
}

static void ft2308_get_capabilities(const struct device *dev, struct display_capabilities *caps)
{
	const struct ft2308_config *config = dev->config;

	memset(caps, 0, sizeof(*caps));
	caps->x_resolution = config->width;
	caps->y_resolution = config->height;
	caps->supported_pixel_formats = PIXEL_FORMAT_RGB_565;
	caps->current_pixel_format = PIXEL_FORMAT_RGB_565;
	caps->current_orientation = DISPLAY_ORIENTATION_NORMAL;
}

static int ft2308_set_pixel_format(const struct device *dev, const enum display_pixel_format pf)
{
	ARG_UNUSED(dev);
	return pf == PIXEL_FORMAT_RGB_565 ? 0 : -ENOTSUP;
}

static DEVICE_API(display, ft2308_api) = {
	.blanking_on = ft2308_blanking_on,
	.blanking_off = ft2308_blanking_off,
	.write = ft2308_write,
	.set_brightness = ft2308_set_brightness,
	.get_capabilities = ft2308_get_capabilities,
	.set_pixel_format = ft2308_set_pixel_format,
};

static void te_handler(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	struct ft2308_data *data = CONTAINER_OF(cb, struct ft2308_data, te_cb);

	ARG_UNUSED(port);
	ARG_UNUSED(pins);
	k_sem_give(&data->te);
}

/*
 * The panel's supplies on, the regulator first, then each switch in the devicetree's order,
 * one at a time so that their inrush currents do not add up; the IC held in reset meanwhile
 */
static int power_on(const struct device *dev)
{
	const struct ft2308_config *config = dev->config;
	int rc;

	rc = gpio_pin_configure_dt(&config->reset, GPIO_OUTPUT_ACTIVE);
	if (rc)
		return rc;
	if (IS_ENABLED(CONFIG_REGULATOR) && config->vin != NULL) {
		rc = regulator_enable(config->vin);
		if (rc)
			return rc;
	}
	for (size_t i = 0; i < config->supply_count; i++) {
		if (!gpio_is_ready_dt(&config->supplies[i]))
			return -ENODEV;
		rc = gpio_pin_configure_dt(&config->supplies[i], GPIO_OUTPUT_ACTIVE);
		if (rc)
			return rc;
		k_msleep(POWER_ON_MS);
	}
	if (IS_ENABLED(CONFIG_REGULATOR) && config->iovcc)
		return device_is_ready(config->iovcc) ? regulator_enable(config->iovcc) : -ENODEV;
	return 0;
}

/* The reset: released, asserted and released again, 10 ms each */
static int reset(const struct device *dev)
{
	const struct ft2308_config *config = dev->config;
	int rc;

	rc = gpio_pin_set_dt(&config->reset, 0);
	k_msleep(10);
	rc = rc ? rc : gpio_pin_set_dt(&config->reset, 1);
	k_msleep(10);
	rc = rc ? rc : gpio_pin_set_dt(&config->reset, 0);
	k_msleep(10);
	return rc;
}

/* Whether the IC answers with its ID, before anything is sent to it */
static int check_id(const struct device *dev)
{
	uint8_t id[3];
	int rc;

	for (size_t i = 0; i < ARRAY_SIZE(id); i++) {
		rc = read_cmd(dev, CMD_ID1 + (i << 8), &id[i]);
		if (rc)
			return rc;
	}
	if (memcmp(id, ft2308_id, sizeof(id)) != 0) {
		LOG_INF("ID %02x %02x %02x: not an FT2308", id[0], id[1], id[2]);
		return -ENODEV;
	}
	return 0;
}

static int ft2308_init(const struct device *dev)
{
	const struct ft2308_config *config = dev->config;
	struct ft2308_data *data = dev->data;
	static const uint8_t dark;
	uint8_t power = 0, signal = 0;
	int rc;

	k_mutex_init(&data->lock);
	data->brightness = config->brightness;
	k_sem_init(&data->te, 0, 1);
	data->dev_cfg = config->dev_cfg;
	if (!device_is_ready(config->bus) || !gpio_is_ready_dt(&config->reset))
		return -ENODEV;

	rc = power_on(dev);
	if (rc == 0)
		rc = reset(dev);
	if (rc == 0)
		rc = check_id(dev);
	for (size_t i = 0; rc == 0 && i < ARRAY_SIZE(ft2308_init_cmds); i++) {
		const struct init_cmd *c = &ft2308_init_cmds[i];

		rc = write_cmd(dev, c->cmd, c->data, c->len);
		if (c->delay_ms)
			k_msleep(c->delay_ms);
	}
	if (rc == 0)
		rc = write_cmd(dev, CMD_BRIGHTNESS, &dark, 1);
	if (rc) {
		/* Not this IC, or none: let another's driver have the panel */
		(void)gpio_pin_set_dt(&config->reset, 1);
		return rc == -ENODEV ? rc : -EIO;
	}

	if (config->te.port != NULL) {
		rc = gpio_pin_configure_dt(&config->te, GPIO_INPUT);
		if (rc == 0)
			rc = gpio_pin_interrupt_configure_dt(&config->te, GPIO_INT_DISABLE);
		if (rc == 0) {
			gpio_init_callback(&data->te_cb, te_handler, BIT(config->te.pin));
			rc = gpio_add_callback(config->te.port, &data->te_cb);
		}
		if (rc)
			return rc;
	}

	/* Whether the commands took: out of sleep 0x10, normal 0x08; TE on 0x80 */
	(void)read_cmd(dev, CMD_POWER_MODE, &power);
	(void)read_cmd(dev, CMD_SIGNAL_MODE, &signal);
	LOG_INF("FT2308, %ux%u: power mode %02x, signal mode %02x", config->width, config->height,
		power, signal);
	return 0;
}

#define FT2308_SUPPLY(node, prop, idx) GPIO_DT_SPEC_GET_BY_IDX(node, prop, idx),

#define FT2308_DEFINE(n)                                                                   \
	BUILD_ASSERT(DT_INST_PROP(n, pixel_align) > 0 &&                                   \
			     BLACK_ROWS % DT_INST_PROP(n, pixel_align) == 0,               \
		     "the black band is not aligned");                                     \
	static uint16_t ft2308_black_##n[DT_INST_PROP(n, width) * BLACK_ROWS];             \
	IF_ENABLED(DT_INST_NODE_HAS_PROP(n, supply_gpios),                                 \
		   (static const struct gpio_dt_spec ft2308_supplies_##n[] = {             \
			    DT_INST_FOREACH_PROP_ELEM(n, supply_gpios, FT2308_SUPPLY) };)) \
	static const struct ft2308_config ft2308_config_##n = {                            \
		.bus = DEVICE_DT_GET(DT_INST_BUS(n)),                                      \
		.dev_id = MSPI_DEVICE_ID_DT_INST(n),                                       \
		.dev_cfg = MSPI_DEVICE_CONFIG_DT_INST(n),                                  \
		.iovcc = DEVICE_DT_GET_OR_NULL(DT_INST_PHANDLE(n, iovcc_supply)),          \
		.vin = DEVICE_DT_GET_OR_NULL(DT_INST_PHANDLE(n, vin_supply)),              \
		.supplies = COND_CODE_1(DT_INST_NODE_HAS_PROP(n, supply_gpios),            \
					(ft2308_supplies_##n), (NULL)),                    \
		.supply_count = DT_INST_PROP_LEN_OR(n, supply_gpios, 0),                   \
		.reset = GPIO_DT_SPEC_INST_GET(n, reset_gpios),                            \
		.te = GPIO_DT_SPEC_INST_GET_OR(n, te_gpios, { 0 }),                        \
		.width = DT_INST_PROP(n, width),                                           \
		.height = DT_INST_PROP(n, height),                                         \
		.align = DT_INST_PROP(n, pixel_align),                                     \
		.brightness = DT_INST_PROP(n, default_brightness),                         \
		.black = ft2308_black_##n,                                                 \
	};                                                                                 \
	static struct ft2308_data ft2308_data_##n;                                         \
	DEVICE_DT_INST_DEFINE(n, ft2308_init, NULL, &ft2308_data_##n, &ft2308_config_##n,  \
			      POST_KERNEL, CONFIG_DISPLAY_INIT_PRIORITY, &ft2308_api);

DT_INST_FOREACH_STATUS_OKAY(FT2308_DEFINE)
