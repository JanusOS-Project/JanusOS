// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The SF32LB52x's LCDC as an MSPI controller, for QSPI panels (sifli,sf32lb-lcdc-mspi), in
 * registers, as SiFli's LCDC HAL drives it for a QSPI panel (LCDC_INTF_SPI_DCX_4DATA and its
 * DDR variant): the LCDC's single transfers carry a command word of up to four bytes on one
 * line, then up to four bytes at a time, or a read of up to four bytes; its layer engine
 * streams an area of pixels from memory, by its own reads, on four lines, after a command
 * word. Zephyr's own driver of the LCDC (sifli,sf32lb-lcdc-mipi-dbi) sends no command over
 * QSPI and has no layer transfers; MIPI DBI has no QSPI.
 *
 * A transfer in MSPI_IO_MODE_QUAD_1_1_4 is pixels: RGB565, an even number of bytes, which the
 * layer engine reads as rows of the widest width it can that divides them. The engine sends
 * each 16-bit pixel most significant byte first (the HAL's RGB565 layer), which is
 * MSPI_BIG_ENDIAN here; MSPI_LITTLE_ENDIAN sends them as they are in memory (its RGB565_SWAP
 * layer). At MSPI_DATA_RATE_S_S_D the pixels go at double data rate, the command word not,
 * and the chip select is released after them with one more clock edge and a reset of the
 * interface, as the HAL does with SPI_LCD_FLAG_DDR_DUMMY_CLOCK. Every other transfer is single
 * line: the command and address make one word (command-length plus address-length at most 4
 * bytes), data follows in the same frame. Reads come back on the data line the devicetree
 * gives the device (sifli,read-data-lines, by its reg). Where the node has read-gpios, a read on
 * a line other than D0 is clocked by the CPU on the pins as GPIOs instead: the LCDC's own read
 * select (SPI_RD_SEL) of D3 read nothing but zeros on the Pro Max+.
 *
 * The chip select is the LCDC's one; the devices are told apart only by their read line, so a
 * board lists more than one only where they are the same panel's possible ICs. The LCDC's
 * tearing effect input is not used: a panel driver waits for its TE itself. A transfer that
 * does not end in its time resets the LCDC, which lets go of the chip select.
 */

#define DT_DRV_COMPAT sifli_sf32lb_lcdc_mspi

#include <zephyr/cache.h>
#include <zephyr/device.h>
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/mspi.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/pm/device.h>
#include <zephyr/drivers/reset.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <register.h>

LOG_MODULE_REGISTER(lcdc, CONFIG_MSPI_LOG_LEVEL);

#define LCDC_COMMAND	 offsetof(LCD_IF_TypeDef, COMMAND)
#define LCDC_STATUS	 offsetof(LCD_IF_TypeDef, STATUS)
#define LCDC_IRQ	 offsetof(LCD_IF_TypeDef, IRQ)
#define LCDC_SETTING	 offsetof(LCD_IF_TypeDef, SETTING)
#define LCDC_CANVAS_TL	 offsetof(LCD_IF_TypeDef, CANVAS_TL_POS)
#define LCDC_CANVAS_BR	 offsetof(LCD_IF_TypeDef, CANVAS_BR_POS)
#define LCDC_CANVAS_BG	 offsetof(LCD_IF_TypeDef, CANVAS_BG)
#define LCDC_L0_CONFIG	 offsetof(LCD_IF_TypeDef, LAYER0_CONFIG)
#define LCDC_L0_TL	 offsetof(LCD_IF_TypeDef, LAYER0_TL_POS)
#define LCDC_L0_BR	 offsetof(LCD_IF_TypeDef, LAYER0_BR_POS)
#define LCDC_L0_FILTER	 offsetof(LCD_IF_TypeDef, LAYER0_FILTER)
#define LCDC_L0_SRC	 offsetof(LCD_IF_TypeDef, LAYER0_SRC)
#define LCDC_L0_FILL	 offsetof(LCD_IF_TypeDef, LAYER0_FILL)
#define LCDC_L0_DECOMP	 offsetof(LCD_IF_TypeDef, LAYER0_DECOMP)
#define LCDC_L1_CONFIG	 offsetof(LCD_IF_TypeDef, LAYER1_CONFIG)
#define LCDC_LCD_CONF	 offsetof(LCD_IF_TypeDef, LCD_CONF)
#define LCDC_LCD_IF_CONF offsetof(LCD_IF_TypeDef, LCD_IF_CONF)
#define LCDC_LCD_SINGLE	 offsetof(LCD_IF_TypeDef, LCD_SINGLE)
#define LCDC_LCD_WR	 offsetof(LCD_IF_TypeDef, LCD_WR)
#define LCDC_LCD_RD	 offsetof(LCD_IF_TypeDef, LCD_RD)
#define LCDC_SPI_IF_CONF offsetof(LCD_IF_TypeDef, SPI_IF_CONF)
#define LCDC_TE_CONF	 offsetof(LCD_IF_TypeDef, TE_CONF)
#define LCDC_TE_CONF2	 offsetof(LCD_IF_TypeDef, TE_CONF2)

/* LCD_CONF: the SPI interface, RGB565 out, as the HAL's SelectIntf() and SetOutFormat() */
#define LCD_CONF_INTF_SPI 1U
#define LCD_CONF_RGB565	  3U
#define LCD_CONF_MASK                                                                             \
	(LCD_IF_LCD_CONF_TARGET_LCD | LCD_IF_LCD_CONF_LCD_INTF_SEL | LCD_IF_LCD_CONF_LCD_FORMAT | \
	 LCD_IF_LCD_CONF_AHB_FORMAT | LCD_IF_LCD_CONF_SPI_LCD_FORMAT |                            \
	 LCD_IF_LCD_CONF_DPI_LCD_FORMAT | LCD_IF_LCD_CONF_JDI_SER_FORMAT |                        \
	 LCD_IF_LCD_CONF_SPI_RD_SEL)

/* SPI_IF_CONF: four lines, four of them data; clock and chip select idle as the HAL has them */
#define SPI_LINE_4_DATA 2U
#define SPI_IF_BASE                                                                               \
	(FIELD_PREP(LCD_IF_SPI_IF_CONF_LINE, SPI_LINE_4_DATA) | LCD_IF_SPI_IF_CONF_SPI_CLK_INIT | \
	 LCD_IF_SPI_IF_CONF_SPI_CS_AUTO_DIS | LCD_IF_SPI_IF_CONF_SPI_CLK_AUTO_DIS |               \
	 LCD_IF_SPI_IF_CONF_SPI_CS_NO_IDLE)
#define SPI_IF_XFER_MASK                                                                          \
	(LCD_IF_SPI_IF_CONF_RD_LEN | LCD_IF_SPI_IF_CONF_WR_LEN | LCD_IF_SPI_IF_CONF_SPI_RD_MODE | \
	 LCD_IF_SPI_IF_CONF_DUMMY_CYCLE)

#define CLK_DIV_MIN 2U
#define CLK_DIV_MAX 255U
/* Positions are 11 bits */
#define POS_MAX 2048U
/*
 * The widest row the layer engine is given: its line buffer's 512 pixels (the HAL's "Line
 * buffer maximum is 512"), which the HAL never goes past as its rows are the areas drawn
 */
#define ROW_MAX 512U
/* Devices, each with the data line it answers reads on */
#define DEV_MAX 4U
/* A single transfer's bytes */
#define SINGLE_MAX 4U
/* A wait for a single transfer: the slowest, 8 bytes at 2 MHz, takes 32 us */
#define SINGLE_US 2000U
/* The code bus's window of the MPI memories, which the LCDC reads on the system bus */
#define MPI_CBUS_START	0x10000000U
#define MPI_CBUS_END	0x20000000U
#define MPI_SBUS_OFFSET 0x50000000U
/* read-gpios: the chip select, the clock, then D0 to D3 */
#define RD_CS	0U
#define RD_CLK	1U
#define RD_D0	2U
#define RD_PINS 6U
/* Each half of a clock of a read clocked by the CPU */
#define RD_HALF_US 1U

struct lcdc_config {
	void (*irq_setup)(void);
	unsigned int irq;
	uintptr_t base;
	const struct pinctrl_dev_config *pcfg;
	struct sf32lb_clock_dt_spec clock;
	struct reset_dt_spec reset;
	/* The data line each device answers reads on, by its reg */
	uint8_t read_line[DEV_MAX];
	/* read-gpios, RD_PINS of them, or NULL */
	const struct gpio_dt_spec *read_gpios;
};

struct lcdc_data {
	struct k_sem eof;
	struct k_mutex lock;
	struct mspi_dev_cfg dev_cfg;
	/* The device the settings are of, and so its read line */
	uint32_t dev_idx;
	uint32_t hclk;
	bool suspended;
};

static uint32_t clk_div(const struct lcdc_data *data, uint32_t freq)
{
	return CLAMP(DIV_ROUND_UP(data->hclk, MAX(freq, 1U)), CLK_DIV_MIN, CLK_DIV_MAX);
}

static void set_div(const struct lcdc_config *config, uint32_t div)
{
	uint32_t v = sys_read32(config->base + LCDC_SPI_IF_CONF);

	v &= ~LCD_IF_SPI_IF_CONF_CLK_DIV;
	v |= FIELD_PREP(LCD_IF_SPI_IF_CONF_CLK_DIV, div);
	sys_write32(v, config->base + LCDC_SPI_IF_CONF);
}

static void set_spi(const struct lcdc_config *config, uint32_t clear, uint32_t set)
{
	uint32_t v = sys_read32(config->base + LCDC_SPI_IF_CONF);

	sys_write32((v & ~clear) | set, config->base + LCDC_SPI_IF_CONF);
}

/* Until neither the layer engine nor a single transfer is busy */
static int wait_idle(const struct lcdc_config *config, uint32_t us)
{
	for (uint32_t n = 0; n < us; n++) {
		if (!(sys_read32(config->base + LCDC_STATUS) & LCD_IF_STATUS_LCD_BUSY) &&
		    !(sys_read32(config->base + LCDC_LCD_SINGLE) & LCD_IF_LCD_SINGLE_LCD_BUSY)) {
			return 0;
		}
		k_busy_wait(1);
	}
	return -ETIMEDOUT;
}

/*
 * The LCDC reset and set up as the HAL's HAL_LCDC_Init() leaves it for a QSPI panel, but its
 * TE off: at boot, and after a transfer that did not end
 */
static int lcdc_setup(const struct device *dev)
{
	const struct lcdc_config *config = dev->config;
	struct lcdc_data *data = dev->data;
	uint32_t v;
	int ret;

	if (config->reset.dev != NULL) {
		ret = reset_line_toggle_dt(&config->reset);
		if (ret < 0) {
			return ret;
		}
	}
	sys_set_bits(config->base + LCDC_SETTING, LCD_IF_SETTING_AUTO_GATE_EN);
	v = sys_read32(config->base + LCDC_LCD_CONF) & ~LCD_CONF_MASK;
	v |= FIELD_PREP(LCD_IF_LCD_CONF_LCD_INTF_SEL, LCD_CONF_INTF_SPI) |
	     FIELD_PREP(LCD_IF_LCD_CONF_LCD_FORMAT, LCD_CONF_RGB565) |
	     FIELD_PREP(LCD_IF_LCD_CONF_SPI_LCD_FORMAT, 1U) |
	     FIELD_PREP(LCD_IF_LCD_CONF_DPI_LCD_FORMAT, 1U) |
	     FIELD_PREP(LCD_IF_LCD_CONF_SPI_RD_SEL, config->read_line[data->dev_idx]);
	sys_write32(v, config->base + LCDC_LCD_CONF);
	sys_write32(SPI_IF_BASE | FIELD_PREP(LCD_IF_SPI_IF_CONF_CLK_DIV,
					     clk_div(data, data->dev_cfg.freq)),
		    config->base + LCDC_SPI_IF_CONF);
	sys_write32(0U, config->base + LCDC_TE_CONF);
	sys_write32(0U, config->base + LCDC_TE_CONF2);
	sys_set_bits(config->base + LCDC_LCD_IF_CONF, LCD_IF_LCD_IF_CONF_LCD_RSTB);
	return 0;
}

/* Send len (1 to 4) bytes of word on one line, most significant first; type 1 for data */
static int single_write(const struct lcdc_config *config, uint32_t word, size_t len, bool type,
			bool last)
{
	int ret = wait_idle(config, SINGLE_US);

	if (ret < 0) {
		return ret;
	}
	set_spi(config,
		LCD_IF_SPI_IF_CONF_WR_LEN | LCD_IF_SPI_IF_CONF_SPI_CS_AUTO_DIS | SPI_IF_XFER_MASK,
		FIELD_PREP(LCD_IF_SPI_IF_CONF_WR_LEN, len - 1U) |
			(last ? LCD_IF_SPI_IF_CONF_SPI_CS_AUTO_DIS : 0U));
	sys_write32(word, config->base + LCDC_LCD_WR);
	sys_write32(LCD_IF_LCD_SINGLE_WR_TRIG | (type ? LCD_IF_LCD_SINGLE_TYPE : 0U),
		    config->base + LCDC_LCD_SINGLE);
	return 0;
}

/* The command and address as one word, MSB first, of at most four bytes */
static int cmd_word(const struct mspi_xfer *req, const struct mspi_xfer_packet *pkt, uint32_t *word,
		    size_t *len)
{
	size_t n = req->cmd_length + req->addr_length;

	if (n == 0 || n > SINGLE_MAX) {
		return -ENOTSUP;
	}
	*word = (req->addr_length ? pkt->address & GENMASK(8 * req->addr_length - 1, 0) : 0U) |
		(req->cmd_length ? pkt->cmd << (8 * req->addr_length) : 0U);
	*len = n;
	return 0;
}

static int tx_single(const struct device *dev, const struct mspi_xfer *req,
		     const struct mspi_xfer_packet *pkt)
{
	const struct lcdc_config *config = dev->config;
	const uint8_t *p = pkt->data_buf;
	uint32_t word, left = pkt->num_bytes;
	size_t len;
	int ret;

	ret = cmd_word(req, pkt, &word, &len);
	if (ret < 0) {
		return ret;
	}
	ret = single_write(config, word, len, false, left == 0 && !req->hold_ce);
	while (ret == 0 && left > 0) {
		size_t l = MIN(left, SINGLE_MAX);

		word = 0;
		for (size_t i = 0; i < l; i++) {
			word = (word << 8) | *p++;
		}
		left -= l;
		ret = single_write(config, word, l, true, left == 0 && !req->hold_ce);
	}
	return ret ? ret : wait_idle(config, SINGLE_US);
}

static int rx_single(const struct device *dev, const struct mspi_xfer *req,
		     const struct mspi_xfer_packet *pkt)
{
	const struct lcdc_config *config = dev->config;
	uint32_t word, v;
	size_t len;
	int ret;

	if (pkt->num_bytes == 0 || pkt->num_bytes > SINGLE_MAX || req->rx_dummy > 7) {
		return -ENOTSUP;
	}
	ret = cmd_word(req, pkt, &word, &len);
	if (ret == 0) {
		ret = single_write(config, word, len, false, false);
	}
	if (ret == 0) {
		ret = wait_idle(config, SINGLE_US);
	}
	if (ret < 0) {
		return ret;
	}
	set_spi(config, SPI_IF_XFER_MASK,
		LCD_IF_SPI_IF_CONF_SPI_CS_AUTO_DIS |
			FIELD_PREP(LCD_IF_SPI_IF_CONF_RD_LEN, pkt->num_bytes - 1U) |
			LCD_IF_SPI_IF_CONF_SPI_RD_MODE |
			FIELD_PREP(LCD_IF_SPI_IF_CONF_DUMMY_CYCLE, req->rx_dummy));
	sys_write32(LCD_IF_LCD_SINGLE_RD_TRIG | LCD_IF_LCD_SINGLE_TYPE,
		    config->base + LCDC_LCD_SINGLE);
	ret = wait_idle(config, SINGLE_US);
	if (ret < 0) {
		return ret;
	}
	v = sys_read32(config->base + LCDC_LCD_RD);
	for (size_t i = 0; i < pkt->num_bytes; i++) {
		pkt->data_buf[i] = (v >> (8 * i)) & 0xffU;
	}
	return 0;
}

/* One clock of a read clocked by the CPU: D0 set to bit, the line read while the clock is high */
static int rd_clock(const struct gpio_dt_spec *g, const struct gpio_dt_spec *line, int bit,
		    uint8_t *in)
{
	int ret = bit < 0 ? 0 : gpio_pin_set_dt(&g[RD_D0], bit);
	int v;

	k_busy_wait(RD_HALF_US);
	ret = ret ? ret : gpio_pin_set_dt(&g[RD_CLK], 1);
	k_busy_wait(RD_HALF_US);
	if (ret == 0 && in != NULL) {
		v = gpio_pin_get_dt(line);
		if (v < 0) {
			ret = v;
		} else {
			*in = (*in << 1) | (uint8_t)v;
		}
	}
	return ret ? ret : gpio_pin_set_dt(&g[RD_CLK], 0);
}

/*
 * A read on a line other than D0 clocked by the CPU: the pins made GPIOs, which a GPIO's setup does
 * on the SF32LB52, the command word sent on D0 most significant bit first, the dummy cycles
 * clocked, then the bytes read on the device's line, pulled up, in the order they come; the pins
 * given back to the LCDC
 */
static int rx_gpio(const struct device *dev, const struct mspi_xfer *req,
		   const struct mspi_xfer_packet *pkt)
{
	const struct lcdc_config *config = dev->config;
	struct lcdc_data *data = dev->data;
	const struct gpio_dt_spec *g = config->read_gpios;
	const struct gpio_dt_spec *line = &g[RD_D0 + config->read_line[data->dev_idx]];
	uint32_t word;
	size_t len;
	int ret, end;

	ret = cmd_word(req, pkt, &word, &len);
	if (ret < 0) {
		return ret;
	}
	ret = gpio_pin_configure_dt(&g[RD_CS], GPIO_OUTPUT_INACTIVE);
	ret = ret ? ret : gpio_pin_configure_dt(&g[RD_CLK], GPIO_OUTPUT_INACTIVE);
	ret = ret ? ret : gpio_pin_configure_dt(&g[RD_D0], GPIO_OUTPUT_INACTIVE);
	ret = ret ? ret : gpio_pin_configure_dt(line, GPIO_INPUT | GPIO_PULL_UP);
	ret = ret ? ret : gpio_pin_set_dt(&g[RD_CS], 1);
	for (int i = 8 * (int)len - 1; ret == 0 && i >= 0; i--) {
		ret = rd_clock(g, line, (word >> i) & 1U, NULL);
	}
	for (uint32_t i = 0; ret == 0 && i < req->rx_dummy; i++) {
		ret = rd_clock(g, line, -1, NULL);
	}
	for (uint32_t i = 0; ret == 0 && i < pkt->num_bytes; i++) {
		pkt->data_buf[i] = 0;
		for (int b = 0; ret == 0 && b < 8; b++) {
			ret = rd_clock(g, line, -1, &pkt->data_buf[i]);
		}
	}
	end = gpio_pin_set_dt(&g[RD_CS], 0);
	ret = ret ? ret : end;
	end = pinctrl_apply_state(config->pcfg, PINCTRL_STATE_DEFAULT);
	return ret ? ret : end;
}

/* The widest row up to ROW_MAX pixels that divides px, and not more than POS_MAX rows */
static int factor(uint32_t px, uint32_t *w, uint32_t *h)
{
	for (uint32_t c = MIN(px, ROW_MAX); c > 0; c--) {
		if (px % c == 0) {
			if (px / c > POS_MAX) {
				return -ENOTSUP;
			}
			*w = c;
			*h = px / c;
			return 0;
		}
	}
	return -ENOTSUP;
}

static void lcdc_isr(const void *arg)
{
	const struct device *dev = arg;
	const struct lcdc_config *config = dev->config;
	struct lcdc_data *data = dev->data;

	if (sys_read32(config->base + LCDC_IRQ) & LCD_IF_IRQ_EOF_STAT) {
		sys_clear_bits(config->base + LCDC_SETTING, LCD_IF_SETTING_EOF_MASK);
		sys_write32(LCD_IF_IRQ_EOF_RAW_STAT, config->base + LCDC_IRQ);
		k_sem_give(&data->eof);
	}
}

/* Pixels by the layer engine, after the command word; the chip select held in between */
static int tx_pixels(const struct device *dev, const struct mspi_xfer *req,
		     const struct mspi_xfer_packet *pkt)
{
	const struct lcdc_config *config = dev->config;
	struct lcdc_data *data = dev->data;
	bool ddr = data->dev_cfg.data_rate == MSPI_DATA_RATE_S_S_D;
	uintptr_t src = (uintptr_t)pkt->data_buf;
	uint32_t w, h, word, div = clk_div(data, data->dev_cfg.freq);
	size_t len;
	int ret;

	if (pkt->num_bytes == 0 || pkt->num_bytes % 2U || src % 2U ||
	    factor(pkt->num_bytes / 2U, &w, &h) < 0) {
		return -ENOTSUP;
	}
	ret = cmd_word(req, pkt, &word, &len);
	if (ret < 0) {
		return ret;
	}
	/* The LCDC reads the pixels from memory itself, past the CPU's cache */
	/* Walking the full 405080-byte buffer after TE costs almost all
     * the slack before the following edge. A clean (never invalidate)
     * by set/way is bounded by the much smaller data cache. */
	if (pkt->num_bytes < 65536 || sys_cache_data_flush_all() != 0)
		sys_cache_data_flush_range(pkt->data_buf, pkt->num_bytes);
	if (src >= MPI_CBUS_START && src < MPI_CBUS_END) {
		src += MPI_SBUS_OFFSET;
	}

	sys_write32(LCD_IF_IRQ_EOF_RAW_STAT, config->base + LCDC_IRQ);
	ret = single_write(config, word, len, false, false);
	if (ret == 0) {
		ret = wait_idle(config, SINGLE_US);
	}
	if (ret < 0) {
		return ret;
	}
	/* The chip select released after the pixels; in DDR only by the reset after them */
	if (!ddr) {
		set_spi(config, 0, LCD_IF_SPI_IF_CONF_SPI_CS_AUTO_DIS);
	}

	sys_write32(0U, config->base + LCDC_CANVAS_BG);
	sys_write32(FIELD_PREP(GENMASK(26, 16), h - 1U) | (w - 1U), config->base + LCDC_CANVAS_BR);
	sys_write32(0U, config->base + LCDC_CANVAS_TL);
	sys_write32(0U, config->base + LCDC_L0_DECOMP);
	/* The layer's own alpha is 255 so its pixels are not blended into the canvas background */
	sys_write32(LCD_IF_LAYER0_CONFIG_ACTIVE | LCD_IF_LAYER0_CONFIG_PREFETCH_EN |
			    FIELD_PREP(LCD_IF_LAYER0_CONFIG_ALPHA, 0xffU) |
			    FIELD_PREP(LCD_IF_LAYER0_CONFIG_WIDTH, w * 2U),
		    config->base + LCDC_L0_CONFIG);
	sys_write32(0U, config->base + LCDC_L0_TL);
	sys_write32(FIELD_PREP(GENMASK(26, 16), h - 1U) | (w - 1U), config->base + LCDC_L0_BR);
	sys_write32((uint32_t)src, config->base + LCDC_L0_SRC);
	sys_write32(0U, config->base + LCDC_L0_FILTER);
	sys_write32((data->dev_cfg.endian == MSPI_XFER_LITTLE_ENDIAN ? LCD_IF_LAYER0_FILL_ENDIAN :
								       0U) |
			    (ddr ? LCD_IF_LAYER0_FILL_BG_MODE : 0U),
		    config->base + LCDC_L0_FILL);
	sys_clear_bits(config->base + LCDC_L1_CONFIG, LCD_IF_LAYER1_CONFIG_ACTIVE);
	if (ddr) {
		set_div(config, MAX(div / 2U, CLK_DIV_MIN));
	}
	sys_clear_bits(config->base + LCDC_SETTING,
		       LCD_IF_SETTING_LINE_DONE_NUM | LCD_IF_SETTING_LINE_DONE_MASK);
	k_sem_reset(&data->eof);
	sys_set_bits(config->base + LCDC_SETTING, LCD_IF_SETTING_EOF_MASK);
	sys_write32(LCD_IF_COMMAND_START, config->base + LCDC_COMMAND);
	if (k_sem_take(&data->eof, K_MSEC(MAX(req->timeout, 1U)))) {
		sys_clear_bits(config->base + LCDC_SETTING, LCD_IF_SETTING_EOF_MASK);
		LOG_ERR("pixels not sent in %u ms: STATUS %08x IRQ %08x", req->timeout,
			sys_read32(config->base + LCDC_STATUS),
			sys_read32(config->base + LCDC_IRQ));
		return -ETIMEDOUT;
	}

	if (ddr) {
		/*
		 * One more clock edge, then the interface reset, which lets go of the chip select
		 */
		sys_clear_bits(config->base + LCDC_L0_FILL, LCD_IF_LAYER0_FILL_BG_MODE);
		set_spi(config, 0, LCD_IF_SPI_IF_CONF_SPI_CLK_POL);
		k_busy_wait(1);
		set_spi(config, LCD_IF_SPI_IF_CONF_SPI_CLK_POL, 0);
		k_busy_wait(1);
		set_spi(config, 0, LCD_IF_SPI_IF_CONF_SPI_CS_AUTO_DIS);
		sys_set_bits(config->base + LCDC_COMMAND, LCD_IF_COMMAND_RESET);
		sys_clear_bits(config->base + LCDC_COMMAND, LCD_IF_COMMAND_RESET);
		set_div(config, div);
	}
	return 0;
}

/* Whether the device's reads are clocked by the CPU: off D0, on a node with read-gpios */
static bool reads_gpio(const struct device *dev)
{
	const struct lcdc_config *config = dev->config;
	const struct lcdc_data *data = dev->data;

	return config->read_gpios != NULL && config->read_line[data->dev_idx] != 0U;
}

static int lcdc_transceive(const struct device *dev, const struct mspi_dev_id *dev_id,
			   const struct mspi_xfer *req)
{
	const struct lcdc_config *config = dev->config;
	struct lcdc_data *data = dev->data;
	int ret = 0;

	ARG_UNUSED(dev_id);
	if (req->async) {
		return -ENOTSUP;
	}
	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->suspended) {
		k_mutex_unlock(&data->lock);
		return -EHOSTDOWN;
	}
	/* A resumed bus may have changed parent rate since its previous frame. */
	pm_device_busy_set(dev);
	ret = sf32lb_clock_control_get_rate_dt(&config->clock, &data->hclk);
	if (!ret)
		set_div(dev->config, clk_div(data, data->dev_cfg.freq));
	for (uint32_t i = 0; ret == 0 && i < req->num_packet; i++) {
		const struct mspi_xfer_packet *pkt = &req->packets[i];

		if (pkt->dir == MSPI_RX && reads_gpio(dev)) {
			ret = rx_gpio(dev, req, pkt);
		} else if (pkt->dir == MSPI_RX) {
			ret = rx_single(dev, req, pkt);
		} else if (data->dev_cfg.io_mode == MSPI_IO_MODE_QUAD_1_1_4) {
			ret = tx_pixels(dev, req, pkt);
		} else if (data->dev_cfg.io_mode == MSPI_IO_MODE_SINGLE) {
			ret = tx_single(dev, req, pkt);
		} else {
			ret = -ENOTSUP;
		}
	}
	if (ret == -ETIMEDOUT) {
		/* A chip select left held, a frame cut short: the LCDC and the frame start over */
		LOG_ERR("transfer did not end");
		(void)lcdc_setup(dev);
	}
	pm_device_busy_clear(dev);
	k_mutex_unlock(&data->lock);
	return ret;
}

/* The device's settings, kept for its next transfers: one chip select, so nothing else */
static int lcdc_dev_config(const struct device *dev, const struct mspi_dev_id *dev_id,
			   const enum mspi_dev_cfg_mask param_mask, const struct mspi_dev_cfg *cfg)
{
	const struct lcdc_config *config = dev->config;
	struct lcdc_data *data = dev->data;
	uint32_t v;

	if (dev_id->dev_idx >= DEV_MAX) {
		return -EINVAL;
	}
	/* The device's read line, whatever else it sets */
	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->suspended) {
		k_mutex_unlock(&data->lock);
		return -EHOSTDOWN;
	}
	data->dev_idx = dev_id->dev_idx;
	v = sys_read32(config->base + LCDC_LCD_CONF) & ~LCD_IF_LCD_CONF_SPI_RD_SEL;
	v |= FIELD_PREP(LCD_IF_LCD_CONF_SPI_RD_SEL, config->read_line[data->dev_idx]);
	sys_write32(v, config->base + LCDC_LCD_CONF);
	k_mutex_unlock(&data->lock);
	if (param_mask == MSPI_DEVICE_CONFIG_NONE) {
		return 0;
	}
	if ((param_mask & MSPI_DEVICE_CONFIG_IO_MODE) && cfg->io_mode != MSPI_IO_MODE_SINGLE &&
	    cfg->io_mode != MSPI_IO_MODE_QUAD_1_1_4) {
		return -ENOTSUP;
	}
	if ((param_mask & MSPI_DEVICE_CONFIG_DATA_RATE) &&
	    cfg->data_rate != MSPI_DATA_RATE_SINGLE && cfg->data_rate != MSPI_DATA_RATE_S_S_D) {
		return -ENOTSUP;
	}
	if ((param_mask & MSPI_DEVICE_CONFIG_CPP) && cfg->cpp != MSPI_CPP_MODE_0) {
		return -ENOTSUP;
	}
	if ((param_mask & MSPI_DEVICE_CONFIG_CE_POL) && cfg->ce_polarity != MSPI_CE_ACTIVE_LOW) {
		return -ENOTSUP;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (param_mask & MSPI_DEVICE_CONFIG_FREQUENCY) {
		data->dev_cfg.freq = cfg->freq;
	}
	if (param_mask & MSPI_DEVICE_CONFIG_IO_MODE) {
		data->dev_cfg.io_mode = cfg->io_mode;
	}
	if (param_mask & MSPI_DEVICE_CONFIG_DATA_RATE) {
		data->dev_cfg.data_rate = cfg->data_rate;
	}
	if (param_mask & MSPI_DEVICE_CONFIG_ENDIAN) {
		data->dev_cfg.endian = cfg->endian;
	}
	k_mutex_unlock(&data->lock);
	return 0;
}

static int lcdc_config(const struct mspi_dt_spec *spec)
{
	ARG_UNUSED(spec);
	return -ENOTSUP;
}

static int lcdc_get_channel_status(const struct device *dev, uint8_t ch)
{
	const struct lcdc_config *config = dev->config;

	struct lcdc_data *data = dev->data;
	int ret;

	ARG_UNUSED(ch);
	if (k_mutex_lock(&data->lock, K_NO_WAIT))
		return -EBUSY;
	ret = data->suspended ? -EHOSTDOWN : wait_idle(config, 1);
	k_mutex_unlock(&data->lock);
	return ret ? -EBUSY : 0;
}

static DEVICE_API(mspi, lcdc_api) = {
	.config = lcdc_config,
	.dev_config = lcdc_dev_config,
	.get_channel_status = lcdc_get_channel_status,
	.transceive = lcdc_transceive,
};

static int lcdc_activate(const struct device *dev)
{
	const struct lcdc_config *config = dev->config;
	struct lcdc_data *data = dev->data;
	int ret;

	ret = sf32lb_clock_control_on_dt(&config->clock);
	if (ret == 0) {
		ret = sf32lb_clock_control_get_rate_dt(&config->clock, &data->hclk);
	}
	if (ret == 0) {
		ret = pinctrl_apply_state(config->pcfg, PINCTRL_STATE_DEFAULT);
	}
	if (ret == 0) {
		ret = lcdc_setup(dev);
	}
	if (ret)
		(void)sf32lb_clock_control_off_dt(&config->clock);
	return ret;
}

#ifdef CONFIG_PM_DEVICE
static int lcdc_suspend(const struct lcdc_config *config)
{
	int rc;

	if (wait_idle(config, SINGLE_US))
		return -EBUSY;
	irq_disable(config->irq);
	/* A software read may have left GPIO output enables behind the mux. */
	if (config->read_gpios) {
		for (size_t i = 0; i < RD_PINS; i++) {
			rc = gpio_pin_configure_dt(&config->read_gpios[i], GPIO_INPUT);
			if (rc)
				goto restore;
		}
	}
	rc = pinctrl_apply_state(config->pcfg, PINCTRL_STATE_SLEEP);
	if (!rc)
		rc = sf32lb_clock_control_off_dt(&config->clock);
	if (!rc)
		return 0;
restore:
	(void)pinctrl_apply_state(config->pcfg, PINCTRL_STATE_DEFAULT);
	irq_enable(config->irq);
	return rc;
}

static int lcdc_pm(const struct device *dev, enum pm_device_action action)
{
	const struct lcdc_config *config = dev->config;
	struct lcdc_data *data = dev->data;
	int rc = -ENOTSUP;

	if (k_mutex_lock(&data->lock, K_NO_WAIT))
		return -EBUSY;
	if (action == PM_DEVICE_ACTION_SUSPEND) {
		rc = lcdc_suspend(config);
		if (!rc)
			data->suspended = true;
	} else if (action == PM_DEVICE_ACTION_RESUME) {
		rc = lcdc_activate(dev);
		if (!rc) {
			k_sem_reset(&data->eof);
			data->suspended = false;
			irq_enable(config->irq);
		} else {
			(void)pinctrl_apply_state(config->pcfg, PINCTRL_STATE_SLEEP);
		}
	}
	k_mutex_unlock(&data->lock);
	return rc;
}
#endif

static int lcdc_init(const struct device *dev)
{
	const struct lcdc_config *config = dev->config;
	struct lcdc_data *data = dev->data;
	int ret;

	k_mutex_init(&data->lock);
	k_sem_init(&data->eof, 0, 1);
	data->dev_cfg.freq = MHZ(1);
	data->dev_cfg.io_mode = MSPI_IO_MODE_SINGLE;
	data->dev_cfg.endian = MSPI_XFER_BIG_ENDIAN;
	if (!sf32lb_clock_is_ready_dt(&config->clock)) {
		return -ENODEV;
	}
	ret = lcdc_activate(dev);
	if (!ret)
		config->irq_setup();
	return ret;
}

#define LCDC_READ_GPIOS(n)                                                                        \
	IF_ENABLED(DT_INST_NODE_HAS_PROP(n, read_gpios),                                          \
		   (BUILD_ASSERT(DT_INST_PROP_LEN(n, read_gpios) == RD_PINS,                      \
				 "read-gpios: CS, CLK and D0 to D3");                             \
		    static const struct gpio_dt_spec lcdc_read_gpios_##n[] = {                    \
			    DT_INST_FOREACH_PROP_ELEM_SEP(n, read_gpios, GPIO_DT_SPEC_GET_BY_IDX, \
							  (, )) };))

#define LCDC_DEFINE(n)                                                                  \
	PINCTRL_DT_INST_DEFINE(n);                                                      \
	LCDC_READ_GPIOS(n)                                                              \
	static void lcdc_irq_setup_##n(void)                                            \
	{                                                                               \
		IRQ_CONNECT(DT_INST_IRQN(n), DT_INST_IRQ(n, priority), lcdc_isr,        \
			    DEVICE_DT_INST_GET(n), 0);                                  \
		irq_enable(DT_INST_IRQN(n));                                            \
	}                                                                               \
	static const struct lcdc_config lcdc_config_##n = {                             \
		.irq = DT_INST_IRQN(n),                                                 \
		.irq_setup = lcdc_irq_setup_##n,                                        \
		.base = DT_INST_REG_ADDR(n),                                            \
		.pcfg = PINCTRL_DT_INST_DEV_CONFIG_GET(n),                              \
		.clock = SF32LB_CLOCK_DT_INST_SPEC_GET(n),                              \
		.reset = RESET_DT_SPEC_INST_GET_OR(n, { 0 }),                           \
		.read_line = DT_INST_PROP(n, sifli_read_data_lines),                    \
		.read_gpios = COND_CODE_1(DT_INST_NODE_HAS_PROP(n, read_gpios),         \
					  (lcdc_read_gpios_##n), (NULL)),               \
	};                                                                              \
	static struct lcdc_data lcdc_data_##n;                                          \
	PM_DEVICE_DT_INST_DEFINE(n, lcdc_pm);                                           \
	DEVICE_DT_INST_DEFINE(n, lcdc_init, PM_DEVICE_DT_INST_GET(n), &lcdc_data_##n,   \
			      &lcdc_config_##n, POST_KERNEL, CONFIG_MSPI_INIT_PRIORITY, \
			      &lcdc_api);

DT_INST_FOREACH_STATUS_OKAY(LCDC_DEFINE)
