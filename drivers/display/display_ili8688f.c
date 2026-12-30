// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Ilitek ILI8688F, a QSPI AMOLED driver IC, on an MSPI bus, as the HK10's 410x494 panel has
 * it. SiFli's SDK has only the ILI8688E, so its settings and init sequence are this driver's
 * own.
 *
 * Over QSPI every command goes as an opcode and a 24-bit address on one line: 0x02 to write
 * registers, 0x03 to read them, then 0x00, the command and 0x00; pixels go with 0x32 and the
 * Write RAM command, on four lines. The IC is recognised by its ID before anything else is sent
 * to it, so that a board whose panel may have another IC can list both
 * and use the one whose driver comes up.
 *
 * Pixels are RGB565 as the CPU stores them; the IC takes each one most significant byte first,
 * which the bus does with mspi-endian = "MSPI_BIG_ENDIAN". The first write of a frame waits
 * for the tearing effect signal (te-gpios) when the display is on. Continue without it if
 * the signal does not arrive.
 */

#define DT_DRV_COMPAT ilitek_ili8688f

#include "janus/drivers/panel_raw.h"

#include "fill.h"
#include "te.h"
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/mspi.h>
#include <zephyr/drivers/mspi/devicetree.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/pm/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

#include <string.h>
#include "trace/ui.h"

LOG_MODULE_REGISTER(display_ili8688f, CONFIG_DISPLAY_LOG_LEVEL);

#define QSPI_WRITE_REG	  0x02U
#define QSPI_READ_REG	  0x03U
#define QSPI_WRITE_PIXELS 0x32U

#define CMD_SLEEP_OUT	0x11U
#define CMD_DISPLAY_OFF 0x28U
#define CMD_DISPLAY_ON	0x29U
#define CMD_CASET	0x2aU
#define CMD_RASET	0x2bU
#define CMD_WRITE_RAM	0x2cU
#define CMD_BRIGHTNESS	0x51U
#define CMD_POWER_MODE	0x0aU
#define CMD_SIGNAL_MODE 0x0eU
#define CMD_ID1		0xdaU

/* The IC's ID, as DA, DB and DC read */
static const uint8_t ili8688f_id[3] = { 0x00, 0x80, 0x00 };

/* Registers are written at 24 MHz and read at 2 MHz */
#define CMD_FREQ  24000000U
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
	uint8_t cmd;
	uint8_t len;
	uint8_t data[4];
	uint8_t delay_ms;
};

/* The init sequence, in two tables, its bare commands bare */
static const struct init_cmd ili8688f_init_cmds[] = {
	{ 0xff, 3, { 0x86, 0x88, 0x00 } }, /* command page 0 */
	{ CMD_CASET, 4, { 0x00, 0x00, 0x01, 0x99 } }, /* columns 0 to 409 */
	{ CMD_RASET, 4, { 0x00, 0x00, 0x01, 0xed } }, /* rows 0 to 493 */
	{ 0x35, 1, { 0x00 } }, /* tearing effect on */
	{ 0x36, 1, { 0x40 } }, /* MADCTL: columns mirrored */
	{ 0xc4, 1, { 0x80 } },
	{ 0x3a, 1, { 0x55 } }, /* RGB565 */
	{ CMD_BRIGHTNESS, 2, { 0x19, 0x00 } },
	{ 0x53, 1, { 0x24 } }, /* brightness control on */
	{ 0x63, 1, { 0xff } },
	{ CMD_SLEEP_OUT, 0, { 0 }, 50 },
	{ 0xff, 3, { 0x86, 0x88, 0x02 } }, /* command page 2 */
	{ 0x16, 1, { 0x14 } },
	{ 0x1e, 1, { 0x14 } },
	{ 0x1f, 1, { 0x12 } },
	{ 0xff, 3, { 0x86, 0x88, 0x00 } }, /* back to page 0 */
};

struct ili8688f_config {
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

struct ili8688f_data {
	struct mspi_dev_cfg dev_cfg;
	struct k_mutex lock;
	struct k_sem te;
	struct gpio_callback te_cb;
#ifdef CONFIG_JANUS_GUI_PROFILE
	uint32_t previous_te;
#endif
	bool on;
	uint8_t brightness;
	bool powered;
	bool vin_enabled, io_enabled;
	size_t enabled;
	struct panel_fill fill;
	bool continuing;
	bool window_set;
	uint16_t x0, y0, x1, y1;
	/* The TE did not come once: writes no longer wait for it */
	bool no_te;
};

/* The bus set up for this IC at freq, for one transfer or a few under the lock */
static int bus_acquire(const struct device *dev, uint32_t freq)
{
	const struct ili8688f_config *config = dev->config;
	struct ili8688f_data *data = dev->data;

	if (!data->powered)
		return -EHOSTDOWN;
	data->dev_cfg.freq = freq;
	return mspi_dev_config(config->bus, &config->dev_id, MSPI_DEVICE_CONFIG_ALL,
			       &data->dev_cfg);
}

/* len bytes to the register at addr, the 24 bits sent after QSPI_WRITE_REG */
static int write_regs(const struct device *dev, uint32_t addr, const uint8_t *buf, size_t len)
{
	const struct ili8688f_config *config = dev->config;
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
	struct ili8688f_data *data = dev->data;
	int rc;

	data->dev_cfg.io_mode = MSPI_IO_MODE_SINGLE;
	rc = bus_acquire(dev, CMD_FREQ);
	return rc ? rc : mspi_transceive(config->bus, &config->dev_id, &xfer);
}

static int write_cmd(const struct device *dev, uint8_t cmd, const uint8_t *buf, size_t len)
{
	return write_regs(dev, (uint32_t)cmd << 8, buf, len);
}

/* len bytes of the register at addr, the 24 bits sent after QSPI_READ_REG */
static int read_regs(const struct device *dev, uint32_t addr, uint8_t *buf, size_t len)
{
	const struct ili8688f_config *config = dev->config;
	struct ili8688f_data *data = dev->data;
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

static int read_cmd(const struct device *dev, uint8_t cmd, uint8_t *val)
{
	return read_regs(dev, (uint32_t)cmd << 8, val, 1);
}

int ili8688f_raw(const struct device *dev, bool read, uint32_t addr, uint8_t *buf, size_t len)
{
	struct ili8688f_data *data = dev->data;
	int rc;

	/* The lock is set up as the driver's init starts, which a deferred device has not yet */
	if (!dev->state->initialized)
		return -EAGAIN;
	k_mutex_lock(&data->lock, K_FOREVER);
	data->window_set = false;
	rc = read ? read_regs(dev, addr, buf, len) : write_regs(dev, addr, buf, len);
	k_mutex_unlock(&data->lock);
	return rc;
}

static int set_window(const struct device *dev, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
	struct ili8688f_data *data = dev->data;
	uint8_t col[4], row[4];
	int rc;

	/* RAMWR restarts at the window origin. On a full update the next
     * TE can be less than 120 us away when LCDC signals completion. */
	if (data->window_set && data->x0 == x0 && data->x1 == x1 && data->y0 == y0 &&
	    data->y1 == y1)
		return 0;
	data->window_set = false;
	sys_put_be16(x0, &col[0]);
	sys_put_be16(x1, &col[2]);
	sys_put_be16(y0, &row[0]);
	sys_put_be16(y1, &row[2]);
	rc = write_cmd(dev, CMD_CASET, col, sizeof(col));
	if (!rc)
		rc = write_cmd(dev, CMD_RASET, row, sizeof(row));
	if (!rc) {
		data->window_set = true;
		data->x0 = x0;
		data->x1 = x1;
		data->y0 = y0;
		data->y1 = y1;
	}
	return rc;
}

/*
 * The next TE, once the display is on and as long as none has failed to come; the IC sends
 * none with its display off
 */
static void wait_te(const struct device *dev)
{
	const struct ili8688f_config *config = dev->config;
	struct ili8688f_data *data = dev->data;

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
	const struct ili8688f_config *config = dev->config;
	struct ili8688f_data *data = dev->data;
	struct mspi_xfer_packet pkt = {
		.dir = MSPI_TX,
		.cmd = QSPI_WRITE_PIXELS,
		.address = (uint32_t)CMD_WRITE_RAM << 8,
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
	/* Each frame waits for one TE edge, including a sequence of partial writes. */
	if (!data->continuing) {
		uint32_t begin = ui_trace_begin();
		wait_te(dev);
		ui_trace_end(UI_TE_WAIT, begin, 1);
	}
	{
		uint32_t begin = ui_trace_begin();
		rc = mspi_transceive(config->bus, &config->dev_id, &xfer);
		ui_trace_end(UI_BUS, begin, rc ? 0 : pkt.num_bytes);
	}
	return rc;
}

static int ili8688f_write(const struct device *dev, const uint16_t x, const uint16_t y,
			  const struct display_buffer_descriptor *desc, const void *buf)
{
	const struct ili8688f_config *config = dev->config;
	struct ili8688f_data *data = dev->data;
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
	if (rc)
		data->window_set = false;
	if (!data->on && !rc)
		panel_fill_add(&data->fill, config->width, y, desc->width, desc->height);
	data->continuing = !rc && desc->frame_incomplete;
	k_mutex_unlock(&data->lock);
	return rc;
}

static int ili8688f_blanking_on(const struct device *dev)
{
	const struct ili8688f_config *config = dev->config;
	struct ili8688f_data *data = dev->data;
	int rc;

	k_mutex_lock(&data->lock, K_FOREVER);
	data->window_set = false;
	rc = write_cmd(dev, CMD_DISPLAY_OFF, NULL, 0);
	if (rc == 0) {
		data->on = false;
		data->fill.rows = 0;
		data->continuing = false;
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
static int ili8688f_blanking_off(const struct device *dev)
{
	const struct ili8688f_config *config = dev->config;
	struct ili8688f_data *data = dev->data;
	uint8_t brightness[2] = { 0 };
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
			k_msleep(20);
			brightness[0] = data->brightness;
			rc = write_cmd(dev, CMD_BRIGHTNESS, brightness, sizeof(brightness));
			data->on = !rc;
		}
		if (rc)
			LOG_ERR("display not turned on (%d)", rc);
	}
	k_mutex_unlock(&data->lock);
	return rc;
}

static int ili8688f_set_brightness(const struct device *dev, const uint8_t brightness)
{
	struct ili8688f_data *data = dev->data;
	uint8_t val[2] = { brightness, 0 };
	int rc;

	k_mutex_lock(&data->lock, K_FOREVER);
	/* Carry requests made while blank across panel power loss. */
	rc = data->on ? write_cmd(dev, CMD_BRIGHTNESS, val, sizeof(val)) : 0;
	if (!rc)
		data->brightness = brightness;
	k_mutex_unlock(&data->lock);
	return rc;
}

static void ili8688f_get_capabilities(const struct device *dev, struct display_capabilities *caps)
{
	const struct ili8688f_config *config = dev->config;

	memset(caps, 0, sizeof(*caps));
	caps->x_resolution = config->width;
	caps->y_resolution = config->height;
	caps->supported_pixel_formats = PIXEL_FORMAT_RGB_565;
	caps->current_pixel_format = PIXEL_FORMAT_RGB_565;
	caps->current_orientation = DISPLAY_ORIENTATION_NORMAL;
}

static int ili8688f_set_pixel_format(const struct device *dev, const enum display_pixel_format pf)
{
	ARG_UNUSED(dev);
	return pf == PIXEL_FORMAT_RGB_565 ? 0 : -ENOTSUP;
}

static DEVICE_API(display, ili8688f_api) = {
	.blanking_on = ili8688f_blanking_on,
	.blanking_off = ili8688f_blanking_off,
	.write = ili8688f_write,
	.set_brightness = ili8688f_set_brightness,
	.get_capabilities = ili8688f_get_capabilities,
	.set_pixel_format = ili8688f_set_pixel_format,
};

static void te_handler(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	struct ili8688f_data *data = CONTAINER_OF(cb, struct ili8688f_data, te_cb);

	ARG_UNUSED(port);
	ARG_UNUSED(pins);
#ifdef CONFIG_JANUS_GUI_PROFILE
	if (data->previous_te)
		ui_trace_end(UI_TE, data->previous_te, 1);
	data->previous_te = ui_trace_begin();
#endif
	k_sem_give(&data->te);
}

/*
 * The panel's supplies on, the regulator first, then each switch in the devicetree's order,
 * one at a time so that their inrush currents do not add up; the IC held in reset meanwhile
 */
static int power_on(const struct device *dev)
{
	const struct ili8688f_config *config = dev->config;
	struct ili8688f_data *data = dev->data;
	int rc;

	rc = gpio_pin_configure_dt(&config->reset, GPIO_OUTPUT_ACTIVE);
	if (rc)
		return rc;
	if (IS_ENABLED(CONFIG_REGULATOR) && config->vin != NULL && !data->vin_enabled) {
		rc = regulator_enable(config->vin);
		if (rc)
			return rc;
		data->vin_enabled = true;
	}
	for (size_t i = 0; i < config->supply_count; i++) {
		if (!gpio_is_ready_dt(&config->supplies[i]))
			return -ENODEV;
		rc = gpio_pin_configure_dt(&config->supplies[i], GPIO_OUTPUT_ACTIVE);
		if (rc)
			return rc;
		data->enabled = i + 1;
		k_msleep(POWER_ON_MS);
	}
	if (IS_ENABLED(CONFIG_REGULATOR) && config->iovcc && !data->io_enabled) {
		if (!device_is_ready(config->iovcc))
			return -ENODEV;
		rc = regulator_enable(config->iovcc);
		if (rc)
			return rc;
		data->io_enabled = true;
	}
	data->powered = true;
	return 0;
}

static int power_off(const struct device *dev)
{
	const struct ili8688f_config *config = dev->config;
	struct ili8688f_data *data = dev->data;
	int rc = 0;

	data->powered = false;
	for (size_t i = 0; i < data->enabled; i++) {
		int err = gpio_pin_set_dt(&config->supplies[i], 0);

		if (!rc)
			rc = err;
	}
	if (!rc)
		data->enabled = 0;
	if (IS_ENABLED(CONFIG_REGULATOR) && data->io_enabled && !rc) {
		rc = regulator_disable(config->iovcc);
		if (!rc)
			data->io_enabled = false;
	}
	if (gpio_pin_set_dt(&config->reset, 1) && !rc)
		rc = -EIO;
	if (IS_ENABLED(CONFIG_REGULATOR) && data->vin_enabled && !rc) {
		rc = regulator_disable(config->vin);
		if (!rc)
			data->vin_enabled = false;
	}
	return rc;
}

/* The reset: released 6 ms, asserted 1 ms, released, then 20 ms */
static int reset(const struct device *dev)
{
	const struct ili8688f_config *config = dev->config;
	int rc;

	rc = gpio_pin_set_dt(&config->reset, 0);
	k_msleep(6);
	rc = rc ? rc : gpio_pin_set_dt(&config->reset, 1);
	k_msleep(1);
	rc = rc ? rc : gpio_pin_set_dt(&config->reset, 0);
	k_msleep(20);
	return rc;
}

/* Whether the IC answers with its ID, before anything is sent to it */
static int check_id(const struct device *dev)
{
	uint8_t id[3];
	int rc;

	for (size_t i = 0; i < ARRAY_SIZE(id); i++) {
		rc = read_cmd(dev, CMD_ID1 + i, &id[i]);
		if (rc)
			return rc;
	}
	if (memcmp(id, ili8688f_id, sizeof(id)) != 0) {
		LOG_INF("ID %02x %02x %02x: not an ILI8688F", id[0], id[1], id[2]);
		return -ENODEV;
	}
	return 0;
}

static int panel_start(const struct device *dev)
{
	struct ili8688f_data *data = dev->data;
	static const uint8_t dark[2];
	int rc;

	data->window_set = false;
	data->fill.rows = 0;
	data->continuing = false;
	data->no_te = false;
	k_sem_reset(&data->te);
	rc = power_on(dev);
	if (rc == 0)
		rc = reset(dev);
	if (rc == 0)
		rc = check_id(dev);
	for (size_t i = 0; rc == 0 && i < ARRAY_SIZE(ili8688f_init_cmds); i++) {
		const struct init_cmd *c = &ili8688f_init_cmds[i];

		rc = write_cmd(dev, c->cmd, c->data, c->len);
		if (c->delay_ms)
			k_msleep(c->delay_ms);
	}
	if (rc == 0)
		rc = write_cmd(dev, CMD_BRIGHTNESS, dark, sizeof(dark));
	if (rc) {
		/* Not this IC, or none: let another's driver have the panel */
		(void)power_off(dev);
		return rc == -ENODEV ? rc : -EIO;
	}

	return 0;
}

#ifdef CONFIG_PM_DEVICE
static int ili8688f_pm(const struct device *dev, enum pm_device_action action)
{
	struct ili8688f_data *data = dev->data;
	static const uint8_t dark[2];
	int rc = -ENOTSUP;

	if (k_mutex_lock(&data->lock, K_NO_WAIT))
		return -EBUSY;
	if (action == PM_DEVICE_ACTION_SUSPEND) {
		if (data->on || data->continuing)
			rc = -EBUSY;
		else
			rc = write_cmd(dev, CMD_BRIGHTNESS, dark, sizeof(dark));
		if (!rc) {
			rc = power_off(dev);
			if (rc && panel_start(dev))
				LOG_ERR("cannot recover panel after suspend error");
		}
	} else if (action == PM_DEVICE_ACTION_RESUME) {
		rc = panel_start(dev);
	}
	k_mutex_unlock(&data->lock);
	return rc;
}
#endif

static int ili8688f_init(const struct device *dev)
{
	const struct ili8688f_config *config = dev->config;
	struct ili8688f_data *data = dev->data;
	uint8_t power = 0, signal = 0;
	int rc;

	k_mutex_init(&data->lock);
	data->brightness = config->brightness;
	k_sem_init(&data->te, 0, 1);
	data->dev_cfg = config->dev_cfg;
	if (!device_is_ready(config->bus) || !gpio_is_ready_dt(&config->reset))
		return -ENODEV;

	rc = panel_start(dev);
	if (rc)
		return rc;

	if (config->te.port != NULL) {
		rc = gpio_pin_configure_dt(&config->te, GPIO_INPUT);
		if (rc == 0)
			rc = gpio_pin_interrupt_configure_dt(&config->te, GPIO_INT_DISABLE);
		if (rc == 0) {
			gpio_init_callback(&data->te_cb, te_handler, BIT(config->te.pin));
			rc = gpio_add_callback(config->te.port, &data->te_cb);
		}
		if (rc) {
			(void)power_off(dev);
			return rc;
		}
	}

	/* Whether the commands took: out of sleep 0x10, normal 0x08; TE on 0x80 */
	(void)read_cmd(dev, CMD_POWER_MODE, &power);
	(void)read_cmd(dev, CMD_SIGNAL_MODE, &signal);
	LOG_INF("ILI8688F, %ux%u: power mode %02x, signal mode %02x", config->width, config->height,
		power, signal);
	return 0;
}

#define ILI8688F_SUPPLY(node, prop, idx) GPIO_DT_SPEC_GET_BY_IDX(node, prop, idx),

#define ILI8688F_DEFINE(n)                                                                     \
	BUILD_ASSERT(DT_INST_PROP(n, pixel_align) > 0 &&                                       \
			     BLACK_ROWS % DT_INST_PROP(n, pixel_align) == 0,                   \
		     "the black band is not aligned");                                         \
	static uint16_t ili8688f_black_##n[DT_INST_PROP(n, width) * BLACK_ROWS];               \
	IF_ENABLED(DT_INST_NODE_HAS_PROP(n, supply_gpios),                                     \
		   (static const struct gpio_dt_spec ili8688f_supplies_##n[] = {               \
			    DT_INST_FOREACH_PROP_ELEM(n, supply_gpios, ILI8688F_SUPPLY) };))   \
	static const struct ili8688f_config ili8688f_config_##n = {                            \
		.bus = DEVICE_DT_GET(DT_INST_BUS(n)),                                          \
		.dev_id = MSPI_DEVICE_ID_DT_INST(n),                                           \
		.dev_cfg = MSPI_DEVICE_CONFIG_DT_INST(n),                                      \
		.iovcc = DEVICE_DT_GET_OR_NULL(DT_INST_PHANDLE(n, iovcc_supply)),              \
		.vin = DEVICE_DT_GET_OR_NULL(DT_INST_PHANDLE(n, vin_supply)),                  \
		.supplies = COND_CODE_1(DT_INST_NODE_HAS_PROP(n, supply_gpios),                \
					(ili8688f_supplies_##n), (NULL)),                      \
		.supply_count = DT_INST_PROP_LEN_OR(n, supply_gpios, 0),                       \
		.reset = GPIO_DT_SPEC_INST_GET(n, reset_gpios),                                \
		.te = GPIO_DT_SPEC_INST_GET_OR(n, te_gpios, { 0 }),                            \
		.width = DT_INST_PROP(n, width),                                               \
		.height = DT_INST_PROP(n, height),                                             \
		.align = DT_INST_PROP(n, pixel_align),                                         \
		.brightness = DT_INST_PROP(n, default_brightness),                             \
		.black = ili8688f_black_##n,                                                   \
	};                                                                                     \
	static struct ili8688f_data ili8688f_data_##n;                                         \
	PM_DEVICE_DT_INST_DEFINE(n, ili8688f_pm);                                              \
	DEVICE_DT_INST_DEFINE(n, ili8688f_init, PM_DEVICE_DT_INST_GET(n), &ili8688f_data_##n,  \
			      &ili8688f_config_##n, POST_KERNEL, CONFIG_DISPLAY_INIT_PRIORITY, \
			      &ili8688f_api);

DT_INST_FOREACH_STATUS_OKAY(ILI8688F_DEFINE)
