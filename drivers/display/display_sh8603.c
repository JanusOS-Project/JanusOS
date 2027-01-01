// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Sino Wealth SH8603, a QSPI AMOLED driver IC, on an MSPI bus, as the HK10 ULTRA3's 412x496 panel
 * has it. The settings, the init sequence and its times are those of the watch's own firmware,
 * and light the panel. That the IC is an SH8603 is known from that firmware alone.
 *
 * It has no ID of its own: DA, DB and DC read 0. What it is recognised by is its state after a
 * reset, before any command: the power mode reads 0x08, the pixel format 0x77 and the ID 0, as
 * measured on one watch. That tells it from no panel and from an ILI8688F, whose ID is another, but
 * not from every other IC, as 0x08 is the reset's value of the standard command set. So only a
 * board whose panel is known to have it may list it, and as its only panel.
 *
 * Over QSPI every command goes as an opcode and a 24-bit address on one line: 0x02 to write
 * registers, 0x03 to read them, then 0x00, the command and 0x00; pixels go with 0x32 and the
 * Write RAM command, on four lines. A command without parameters goes with one 0 byte.
 *
 * Pixels are RGB565 as the CPU stores them; the IC takes each one most significant byte first,
 * which the bus does with mspi-endian = "MSPI_BIG_ENDIAN". The first write of a frame waits
 * for the tearing effect signal (te-gpios) when the display is on. Continue without it if
 * the signal does not arrive.
 */

#define DT_DRV_COMPAT sinowealth_sh8603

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

LOG_MODULE_REGISTER(display_sh8603, CONFIG_DISPLAY_LOG_LEVEL);

#define QSPI_WRITE_REG	  0x02U
#define QSPI_READ_REG	  0x03U
#define QSPI_WRITE_PIXELS 0x32U

#define CMD_POWER_MODE	 0x0aU
#define CMD_PIXEL_FORMAT 0x0cU
#define CMD_SIGNAL_MODE	 0x0eU
#define CMD_SLEEP_IN	 0x10U
#define CMD_SLEEP_OUT	 0x11U
#define CMD_DISPLAY_OFF	 0x28U
#define CMD_DISPLAY_ON	 0x29U
#define CMD_CASET	 0x2aU
#define CMD_RASET	 0x2bU
#define CMD_WRITE_RAM	 0x2cU
#define CMD_BRIGHTNESS	 0x51U
#define CMD_ID1		 0xdaU
#define CMD_ID2		 0xdbU
#define CMD_ID3		 0xdcU

/* Registers are written at the pixels' 48 MHz and read at 2 MHz */
#define CMD_FREQ  48000000U
#define READ_FREQ 2000000U

/* How long the supplies take to come up once switched on: SiFli's SDK waits 500 us */
#define POWER_ON_MS 10
/* The reset's length, and the IC's start after it */
#define RESET_MS 10
#define START_MS 160
/* From sleep in to the supplies switched off */
#define SLEEP_IN_MS 120
/* A TE comes every 20.3 ms, 49.2 Hz, as measured: one later than this does not come */
#define TE_TIMEOUT_MS 50
/* A full screen goes out in 17 ms at 48 MHz */
#define XFER_TIMEOUT_MS 200
/* Rows of black the IC's memory is cleared with at a time, a multiple of the alignment */
#define BLACK_ROWS 40

/* What the IC answers after a reset and before any command */
static const struct {
	uint8_t cmd;
	uint8_t value;
} sh8603_after_reset[] = {
	{ CMD_POWER_MODE, 0x08 }, { CMD_PIXEL_FORMAT, 0x77 }, { CMD_ID1, 0x00 },
	{ CMD_ID2, 0x00 },	  { CMD_ID3, 0x00 },
};

struct init_cmd {
	uint8_t cmd;
	uint8_t len;
	uint8_t data[4];
	uint8_t delay_ms;
};

/* The watch's own firmware's sequence; a black frame and the display on once more follow it */
static const struct init_cmd sh8603_init_cmds[] = {
	{ CMD_SLEEP_OUT, 0, { 0 }, 10 },
	{ CMD_CASET, 4, { 0x00, 0x00, 0x01, 0x9b } }, /* columns 0 to 411 */
	{ CMD_RASET, 4, { 0x00, 0x00, 0x01, 0xef } }, /* rows 0 to 495 */
	{ 0x44, 2, { 0x01, 0x0a } }, /* tearing effect at line 266 */
	{ 0x35, 1, { 0x00 } }, /* tearing effect on */
	{ 0x3a, 1, { 0x55 } }, /* RGB565 */
	{ CMD_BRIGHTNESS, 1, { 0x2a } },
	{ 0x53, 1, { 0x20 } }, /* brightness control on, without dimming */
	{ 0x91, 1, { 0x02 }, 80 }, /* the frame rate; the TE then comes at 49.2 Hz */
	{ CMD_DISPLAY_ON, 0, { 0 }, 80 },
};

struct sh8603_config {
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

struct sh8603_data {
	struct mspi_dev_cfg dev_cfg;
	struct k_mutex lock;
	struct k_sem te;
	struct gpio_callback te_cb;
#ifdef CONFIG_JANUS_GUI_PROFILE
	uint32_t previous_te;
#endif
	/* The lock is there, for sh8603_raw() */
	bool started;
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
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;

	if (!data->powered)
		return -EHOSTDOWN;
	data->dev_cfg.freq = freq;
	return mspi_dev_config(config->bus, &config->dev_id, MSPI_DEVICE_CONFIG_ALL,
			       &data->dev_cfg);
}

/* len bytes to the register at addr, the 24 bits sent after QSPI_WRITE_REG */
static int write_regs(const struct device *dev, uint32_t addr, const uint8_t *buf, size_t len)
{
	static const uint8_t pad;
	const struct sh8603_config *config = dev->config;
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
	struct sh8603_data *data = dev->data;
	int rc;

	if (len == 0) {
		pkt.num_bytes = 1;
		pkt.data_buf = (uint8_t *)&pad;
	}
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
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;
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

/* After an init that failed too: the panel has kept its supplies then, and the bus is its own */
int sh8603_raw(const struct device *dev, bool read, uint32_t addr, uint8_t *buf, size_t len)
{
	struct sh8603_data *data = dev->data;
	int rc;

	if (!data->started)
		return -EAGAIN;
	k_mutex_lock(&data->lock, K_FOREVER);
	data->window_set = false;
	rc = read ? read_regs(dev, addr, buf, len) : write_regs(dev, addr, buf, len);
	k_mutex_unlock(&data->lock);
	return rc;
}

static int set_window(const struct device *dev, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
	struct sh8603_data *data = dev->data;
	uint8_t col[4], row[4];
	int rc;

	/* RAMWR restarts at the window origin: a full update needs no more commands after its TE */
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

/* The next TE, once the display is on and as long as none has failed to come */
static void wait_te(const struct device *dev)
{
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;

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
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;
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

/* All of the IC's memory black; with the lock held */
static int clear(const struct device *dev)
{
	const struct sh8603_config *config = dev->config;
	int rc = 0;

	for (uint16_t y = 0; y < config->height && rc == 0; y += BLACK_ROWS)
		rc = write_area(dev, 0, y, config->width, MIN(BLACK_ROWS, config->height - y),
				config->black);
	return rc;
}

static int sh8603_write(const struct device *dev, const uint16_t x, const uint16_t y,
			const struct display_buffer_descriptor *desc, const void *buf)
{
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;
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

static int sh8603_blanking_on(const struct device *dev)
{
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;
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
 * enabling the AMOLED. The brightness goes first, as in the watch's own firmware.
 */
static int sh8603_blanking_off(const struct device *dev)
{
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;
	int rc = 0;

	k_mutex_lock(&data->lock, K_FOREVER);
	if (!data->on) {
		if (!panel_fill_whole(&data->fill, config->height))
			rc = clear(dev);
		if (rc == 0)
			rc = write_cmd(dev, CMD_BRIGHTNESS, &data->brightness, 1);
		if (rc == 0)
			rc = write_cmd(dev, CMD_DISPLAY_ON, NULL, 0);
		if (rc)
			LOG_ERR("display not turned on (%d)", rc);
		else
			data->on = true;
	}
	k_mutex_unlock(&data->lock);
	return rc;
}

static int sh8603_set_brightness(const struct device *dev, const uint8_t brightness)
{
	struct sh8603_data *data = dev->data;
	int rc;

	k_mutex_lock(&data->lock, K_FOREVER);
	/* Carry requests made while blank across panel power loss. */
	rc = data->on ? write_cmd(dev, CMD_BRIGHTNESS, &brightness, 1) : 0;
	if (!rc)
		data->brightness = brightness;
	k_mutex_unlock(&data->lock);
	return rc;
}

static void sh8603_get_capabilities(const struct device *dev, struct display_capabilities *caps)
{
	const struct sh8603_config *config = dev->config;

	memset(caps, 0, sizeof(*caps));
	caps->x_resolution = config->width;
	caps->y_resolution = config->height;
	caps->supported_pixel_formats = PIXEL_FORMAT_RGB_565;
	caps->current_pixel_format = PIXEL_FORMAT_RGB_565;
	caps->current_orientation = DISPLAY_ORIENTATION_NORMAL;
}

static int sh8603_set_pixel_format(const struct device *dev, const enum display_pixel_format pf)
{
	ARG_UNUSED(dev);
	return pf == PIXEL_FORMAT_RGB_565 ? 0 : -ENOTSUP;
}

static DEVICE_API(display, sh8603_api) = {
	.blanking_on = sh8603_blanking_on,
	.blanking_off = sh8603_blanking_off,
	.write = sh8603_write,
	.set_brightness = sh8603_set_brightness,
	.get_capabilities = sh8603_get_capabilities,
	.set_pixel_format = sh8603_set_pixel_format,
};

static void te_handler(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	struct sh8603_data *data = CONTAINER_OF(cb, struct sh8603_data, te_cb);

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
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;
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

#ifdef CONFIG_PM_DEVICE
static int power_off(const struct device *dev)
{
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;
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
#endif

static int reset(const struct device *dev)
{
	const struct sh8603_config *config = dev->config;
	int rc;

	rc = gpio_pin_set_dt(&config->reset, 1);
	k_msleep(RESET_MS);
	rc = rc ? rc : gpio_pin_set_dt(&config->reset, 0);
	k_msleep(START_MS);
	return rc;
}

/* Whether the IC answers as an SH8603 does after its reset, before anything is sent to it */
static int check_ic(const struct device *dev)
{
	uint8_t val[ARRAY_SIZE(sh8603_after_reset)];
	bool same = true;
	int rc;

	for (size_t i = 0; i < ARRAY_SIZE(val); i++) {
		rc = read_cmd(dev, sh8603_after_reset[i].cmd, &val[i]);
		if (rc)
			return rc;
		same = same && val[i] == sh8603_after_reset[i].value;
	}
	if (!same) {
		LOG_INF("power mode %02x, pixel format %02x, ID %02x %02x %02x: not an SH8603",
			val[0], val[1], val[2], val[3], val[4]);
		return -ENODEV;
	}
	return 0;
}

/*
 * The panel from its supplies on to black and lit, with the lock held. It shows what its memory
 * comes up with for the time the display takes to turn on, as with the watch's own firmware, whose
 * order this is. It keeps its supplies if this fails.
 */
static int panel_start(const struct device *dev)
{
	struct sh8603_data *data = dev->data;
	int rc;

	data->on = false;
	data->window_set = false;
	data->fill.rows = 0;
	data->continuing = false;
	data->no_te = false;
	k_sem_reset(&data->te);
	rc = power_on(dev);
	if (rc == 0)
		rc = reset(dev);
	if (rc == 0)
		rc = check_ic(dev);
	for (size_t i = 0; rc == 0 && i < ARRAY_SIZE(sh8603_init_cmds); i++) {
		const struct init_cmd *c = &sh8603_init_cmds[i];

		rc = write_cmd(dev, c->cmd, c->data, c->len);
		if (c->delay_ms)
			k_msleep(c->delay_ms);
	}
	if (rc == 0)
		rc = clear(dev);
	if (rc == 0)
		rc = write_cmd(dev, CMD_DISPLAY_ON, NULL, 0);
	return rc;
}

#ifdef CONFIG_PM_DEVICE
static int sh8603_pm(const struct device *dev, enum pm_device_action action)
{
	struct sh8603_data *data = dev->data;
	int rc = -ENOTSUP;

	if (k_mutex_lock(&data->lock, K_NO_WAIT))
		return -EBUSY;
	if (action == PM_DEVICE_ACTION_SUSPEND) {
		/* Dark already, but for a panel that was started and never written to */
		rc = data->on || data->continuing ? -EBUSY :
						    write_cmd(dev, CMD_DISPLAY_OFF, NULL, 0);
		if (!rc)
			rc = write_cmd(dev, CMD_SLEEP_IN, NULL, 0);
		if (!rc) {
			k_msleep(SLEEP_IN_MS);
			rc = power_off(dev);
			if (rc && panel_start(dev))
				LOG_ERR("cannot recover panel after suspend error");
		}
	} else if (action == PM_DEVICE_ACTION_RESUME) {
		rc = panel_start(dev);
		if (rc)
			(void)power_off(dev);
	}
	k_mutex_unlock(&data->lock);
	return rc;
}
#endif

static int te_init(const struct device *dev)
{
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;
	int rc;

	if (config->te.port == NULL)
		return 0;
	rc = gpio_pin_configure_dt(&config->te, GPIO_INPUT);
	if (rc == 0)
		rc = gpio_pin_interrupt_configure_dt(&config->te, GPIO_INT_DISABLE);
	if (rc == 0) {
		gpio_init_callback(&data->te_cb, te_handler, BIT(config->te.pin));
		rc = gpio_add_callback(config->te.port, &data->te_cb);
	}
	return rc;
}

static int sh8603_init(const struct device *dev)
{
	const struct sh8603_config *config = dev->config;
	struct sh8603_data *data = dev->data;
	uint8_t power = 0, format = 0, signal = 0;
	int rc;

	k_mutex_init(&data->lock);
	data->brightness = config->brightness;
	k_sem_init(&data->te, 0, 1);
	data->dev_cfg = config->dev_cfg;
	if (!device_is_ready(config->bus) || !gpio_is_ready_dt(&config->reset))
		return -ENODEV;
	data->started = true;

	rc = te_init(dev);
	if (rc)
		return rc;
	k_mutex_lock(&data->lock, K_FOREVER);
	rc = panel_start(dev);
	if (rc == 0) {
		/*
		 * Whether the commands took: as measured they read 0x9c, 0x55 for RGB565, and 0x80
		 * for the TE on
		 */
		(void)read_cmd(dev, CMD_POWER_MODE, &power);
		(void)read_cmd(dev, CMD_PIXEL_FORMAT, &format);
		(void)read_cmd(dev, CMD_SIGNAL_MODE, &signal);
		LOG_INF("SH8603, %ux%u: power mode %02x, pixel format %02x, signal mode %02x",
			config->width, config->height, power, format, signal);
	} else {
		/* No other driver waits for this panel: it stays on for a developer's commands */
		LOG_ERR("the panel does not start (%d)", rc);
	}
	k_mutex_unlock(&data->lock);
	return rc;
}

#define SH8603_SUPPLY(node, prop, idx) GPIO_DT_SPEC_GET_BY_IDX(node, prop, idx),

#define SH8603_DEFINE(n)                                                                     \
	BUILD_ASSERT(DT_INST_PROP(n, pixel_align) > 0 &&                                     \
			     BLACK_ROWS % DT_INST_PROP(n, pixel_align) == 0,                 \
		     "the black band is not aligned");                                       \
	BUILD_ASSERT(DT_INST_PROP(n, width) % DT_INST_PROP(n, pixel_align) == 0 &&           \
			     DT_INST_PROP(n, height) % DT_INST_PROP(n, pixel_align) == 0,    \
		     "the panel's size is not aligned");                                     \
	static uint16_t sh8603_black_##n[DT_INST_PROP(n, width) * BLACK_ROWS];               \
	IF_ENABLED(DT_INST_NODE_HAS_PROP(n, supply_gpios),                                   \
		   (static const struct gpio_dt_spec sh8603_supplies_##n[] = {               \
			    DT_INST_FOREACH_PROP_ELEM(n, supply_gpios, SH8603_SUPPLY) };))   \
	static const struct sh8603_config sh8603_config_##n = {                              \
		.bus = DEVICE_DT_GET(DT_INST_BUS(n)),                                        \
		.dev_id = MSPI_DEVICE_ID_DT_INST(n),                                         \
		.dev_cfg = MSPI_DEVICE_CONFIG_DT_INST(n),                                    \
		.iovcc = DEVICE_DT_GET_OR_NULL(DT_INST_PHANDLE(n, iovcc_supply)),            \
		.vin = DEVICE_DT_GET_OR_NULL(DT_INST_PHANDLE(n, vin_supply)),                \
		.supplies = COND_CODE_1(DT_INST_NODE_HAS_PROP(n, supply_gpios),              \
					(sh8603_supplies_##n), (NULL)),                      \
		.supply_count = DT_INST_PROP_LEN_OR(n, supply_gpios, 0),                     \
		.reset = GPIO_DT_SPEC_INST_GET(n, reset_gpios),                              \
		.te = GPIO_DT_SPEC_INST_GET_OR(n, te_gpios, { 0 }),                          \
		.width = DT_INST_PROP(n, width),                                             \
		.height = DT_INST_PROP(n, height),                                           \
		.align = DT_INST_PROP(n, pixel_align),                                       \
		.brightness = DT_INST_PROP(n, default_brightness),                           \
		.black = sh8603_black_##n,                                                   \
	};                                                                                   \
	static struct sh8603_data sh8603_data_##n;                                           \
	PM_DEVICE_DT_INST_DEFINE(n, sh8603_pm);                                              \
	DEVICE_DT_INST_DEFINE(n, sh8603_init, PM_DEVICE_DT_INST_GET(n), &sh8603_data_##n,    \
			      &sh8603_config_##n, POST_KERNEL, CONFIG_DISPLAY_INIT_PRIORITY, \
			      &sh8603_api);

DT_INST_FOREACH_STATUS_OKAY(SH8603_DEFINE)
