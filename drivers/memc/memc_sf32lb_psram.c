// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The OPI PSRAM in an SF32LB52x's package (APS6408 or APS12808) on its MPI controller, set up
 * for the CPU's reads and writes through the controller's memory window, as SiFli's
 * HAL_OPI_PSRAM_Init() and the SDK's boot loader set it up, in registers: the controller's
 * delays measured by its own calibration, its chip select timing for the PSRAM's clock, OPI
 * DDR mode, and the PSRAM's fixed read and write latencies for that clock. Its vendor ID is
 * read back last, so that a PSRAM that does not answer fails here and not at its first use.
 * As in tools/ramboot/stage1's earlier setup through the HAL, the PSRAM is not sent its global
 * reset, and the controller's AHB watchdog is left off.
 *
 * The clock is the controller's as the clock driver gives it (the devicetree's
 * sifli,mpiN-clk-src), the PSRAM's half of it, as the bus is double data rate. The pads are
 * the devicetree's pin state, the package's; the supply its vdd-supply, the 1.8 V LDO.
 *
 * A PSRAM that holds the running code or its stack, as it does for any image started from
 * it, is left as it is: set up again under the CPU, it would stop the CPU.
 */

#define DT_DRV_COMPAT sifli_sf32lb_mpi_psram

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#include "sf32lb_opi.h"

#include <register.h>

LOG_MODULE_REGISTER(psram, CONFIG_MEMC_LOG_LEVEL);

#define MPI_CR	  offsetof(MPI_TypeDef, CR)
#define MPI_DR	  offsetof(MPI_TypeDef, DR)
#define MPI_DCR	  offsetof(MPI_TypeDef, DCR)
#define MPI_PSCLR offsetof(MPI_TypeDef, PSCLR)
#define MPI_SR	  offsetof(MPI_TypeDef, SR)
#define MPI_SCR	  offsetof(MPI_TypeDef, SCR)
#define MPI_CMDR1 offsetof(MPI_TypeDef, CMDR1)
#define MPI_AR1	  offsetof(MPI_TypeDef, AR1)
#define MPI_ABR1  offsetof(MPI_TypeDef, ABR1)
#define MPI_DLR1  offsetof(MPI_TypeDef, DLR1)
#define MPI_CCR1  offsetof(MPI_TypeDef, CCR1)
#define MPI_HCMDR offsetof(MPI_TypeDef, HCMDR)
#define MPI_HRABR offsetof(MPI_TypeDef, HRABR)
#define MPI_HRCCR offsetof(MPI_TypeDef, HRCCR)
#define MPI_HWCCR offsetof(MPI_TypeDef, HWCCR)
#define MPI_MISCR offsetof(MPI_TypeDef, MISCR)
#define MPI_CIR	  offsetof(MPI_TypeDef, CIR)
#define MPI_TIMR  offsetof(MPI_TypeDef, TIMR)
#define MPI_CALCR offsetof(MPI_TypeDef, CALCR)

/* A phase's lines in CCR1, HRCCR and HWCCR: 7 is OPI double data rate */
#define LINES_OPI_DDR 7U

/* Command, 4-byte address and data all in OPI DDR, as every access to the PSRAM is */
#define CCR_OPI(dummy)                                                                          \
	(FIELD_PREP(MPI_CCR1_IMODE_Msk, LINES_OPI_DDR) |                                        \
	 FIELD_PREP(MPI_CCR1_ADMODE_Msk, LINES_OPI_DDR) | FIELD_PREP(MPI_CCR1_ADSIZE_Msk, 3U) | \
	 FIELD_PREP(MPI_CCR1_DCYC_Msk, (dummy)) | FIELD_PREP(MPI_CCR1_DMODE_Msk, LINES_OPI_DDR))

/* The PSRAM's commands: linear burst read and write, mode register write */
#define OPSRAM_READ	0x00U
#define OPSRAM_WRITE	0x80U
#define OPSRAM_MR_READ	0x40U
#define OPSRAM_MR_WRITE 0xc0U
/* Its mode registers: MR0 latency and drive, MR1 vendor, MR4 write latency, MR8 burst length */
#define MR0 0U
#define MR1 1U
#define MR4 4U
#define MR8 8U
/* MR1's vendor ID: AP Memory's */
#define MR1_VENDOR_Msk	 GENMASK(4, 0)
#define MR1_VENDOR_APMEM 0x0dU
/* MR8: bursts wrap at 1 KB (2 KB on APS12808), as the HAL sets them */
#define MR8_BURST_WRAP_1K 0x03U

/* How long the PMU's 1.8 V LDO takes to come up, as the HAL waits for it */
#define SUPPLY_UP_US 5000U
/* How long the delay calibration is left alone before it is polled, as the HAL waits */
#define CAL_SETTLE_US 20U
#define POLL_US	      10U
#define POLL_MAX      10000U

struct memc_sf32lb_psram_config {
	uintptr_t base;
	uintptr_t mem;
	size_t size;
	const struct pinctrl_dev_config *pcfg;
	struct sf32lb_clock_dt_spec clock;
	const struct device *supply;
};

/* The PSRAM's system bus alias, where an image's data and stack are */
#define SBUS_OFFSET 0x50000000U

static bool in_psram(const struct memc_sf32lb_psram_config *config, uintptr_t a)
{
	return (a >= config->mem && a < config->mem + config->size) ||
	       (a >= config->mem + SBUS_OFFSET && a < config->mem + SBUS_OFFSET + config->size);
}

/* Whether this code, or the stack it runs on, is in the PSRAM */
static bool runs_from(const struct memc_sf32lb_psram_config *config)
{
	uintptr_t sp = (uintptr_t)__builtin_frame_address(0);

	return in_psram(config, (uintptr_t)runs_from) || in_psram(config, sp);
}

static int wait_bits(uintptr_t reg, uint32_t mask)
{
	for (uint32_t n = 0; n < POLL_MAX; n++) {
		if ((sys_read32(reg) & mask) != 0U) {
			return 0;
		}
		k_busy_wait(POLL_US);
	}
	return -ETIMEDOUT;
}

/* Write one of the PSRAM's mode registers, in OPI DDR, two bytes of data */
static int mr_write(const struct memc_sf32lb_psram_config *config, uint8_t reg, uint8_t value)
{
	int ret;

	sys_write32(CCR_OPI(0) | MPI_CCR1_FMODE, config->base + MPI_CCR1);
	sys_write32(1U, config->base + MPI_DLR1);
	sys_write32(value, config->base + MPI_DR);
	sys_write32(reg, config->base + MPI_AR1);
	sys_write32(OPSRAM_MR_WRITE, config->base + MPI_CMDR1);
	ret = wait_bits(config->base + MPI_SR, MPI_SR_TCF);
	sys_write32(MPI_SCR_TCFC, config->base + MPI_SCR);
	return ret;
}

/*
 * Read one of the PSRAM's mode registers, at its latency code's latency, which fixed latency
 * does not double for registers, as HAL_MPI_MR_READ() has it: a PSRAM that does not answer
 * times out here, rather than stalling the first read of its window
 */
static int mr_read(const struct memc_sf32lb_psram_config *config, uint8_t reg, uint8_t lat,
		   uint8_t *value)
{
	int ret;

	sys_write32(CCR_OPI(lat - 1U), config->base + MPI_CCR1);
	sys_write32(1U, config->base + MPI_DLR1);
	sys_write32(reg, config->base + MPI_AR1);
	sys_write32(OPSRAM_MR_READ, config->base + MPI_CMDR1);
	ret = wait_bits(config->base + MPI_SR, MPI_SR_TCF);
	sys_write32(MPI_SCR_TCFC, config->base + MPI_SCR);
	*value = (uint8_t)sys_read32(config->base + MPI_DR);
	return ret;
}

/*
 * The controller's own measure of its delay line at half its clock, from which the clock's and
 * DQS's delays are set (SCKDLY = d - 1, DQSDLY = d - 4)
 */
static int calibrate(const struct memc_sf32lb_psram_config *config, uint8_t *d)
{
	int ret;

	sys_write32(2U, config->base + MPI_PSCLR);
	sys_clear_bits(config->base + MPI_MISCR, MPI_MISCR_SCKINV);
	sys_set_bits(config->base + MPI_CALCR, MPI_CALCR_EN);
	k_busy_wait(CAL_SETTLE_US);
	ret = wait_bits(config->base + MPI_CALCR, MPI_CALCR_DONE);
	*d = FIELD_GET(MPI_CALCR_DELAY_Msk, sys_read32(config->base + MPI_CALCR));
	sys_clear_bits(config->base + MPI_CALCR, MPI_CALCR_EN);
	sys_write32(1U, config->base + MPI_PSCLR);
	if (ret == 0 && *d < 4U) {
		ret = -EIO;
	}
	return ret;
}

static int memc_sf32lb_psram_init(const struct device *dev)
{
	const struct memc_sf32lb_psram_config *config = dev->config;
	const struct cs_timing *cs = s_cs_timing;
	const struct latency *lat = s_latency;
	uint32_t rate, dev_hz, val;
	uint8_t d, r_lat, mr1;
	int ret;

	if (runs_from(config)) {
		LOG_INF("running from the PSRAM: left as it is");
		return 0;
	}

	if (IS_ENABLED(CONFIG_REGULATOR) && config->supply != NULL) {
		ret = regulator_enable(config->supply);
		if (ret < 0) {
			return ret;
		}
		k_busy_wait(SUPPLY_UP_US);
	}

	ret = pinctrl_apply_state(config->pcfg, PINCTRL_STATE_DEFAULT);
	if (ret < 0) {
		return ret;
	}

	if (!sf32lb_clock_is_ready_dt(&config->clock)) {
		return -ENODEV;
	}
	ret = sf32lb_clock_control_on_dt(&config->clock);
	if (ret < 0) {
		return ret;
	}
	ret = sf32lb_clock_control_get_rate_dt(&config->clock, &rate);
	if (ret < 0) {
		return ret;
	}
	dev_hz = rate / 2U;

	/* The HAL's defaults: command timeout, interval and alternate bytes, unused here */
	sys_write32(0xffU, config->base + MPI_TIMR);
	sys_write32(0x50005000U, config->base + MPI_CIR);
	sys_write32(0xffU, config->base + MPI_ABR1);
	sys_write32(0xffU, config->base + MPI_HRABR);

	ret = calibrate(config, &d);
	if (ret < 0) {
		LOG_ERR("delay calibration failed (%d)", ret);
		return ret;
	}

	while (dev_hz > cs->max_hz) {
		cs++;
	}
	val = sys_read32(config->base + MPI_DCR);
	val &= ~(MPI_DCR_CSLMAX_Msk | MPI_DCR_CSLMIN_Msk | MPI_DCR_CSHMIN_Msk | MPI_DCR_TRCMIN_Msk |
		 MPI_DCR_RBSIZE_Msk);
	val |= FIELD_PREP(MPI_DCR_CSLMAX_Msk, cs->cslmax) | FIELD_PREP(MPI_DCR_CSLMIN_Msk, CSLMIN) |
	       FIELD_PREP(MPI_DCR_CSHMIN_Msk, cs->cshmin) |
	       FIELD_PREP(MPI_DCR_TRCMIN_Msk, cs->trcmin) | FIELD_PREP(MPI_DCR_RBSIZE_Msk, RBSIZE) |
	       MPI_DCR_DQSE;
	sys_write32(val, config->base + MPI_DCR);

	val = sys_read32(config->base + MPI_MISCR);
	val &= ~(MPI_MISCR_DQSDLY_Msk | MPI_MISCR_SCKDLY_Msk | MPI_MISCR_SCKINV);
	val |= FIELD_PREP(MPI_MISCR_DQSDLY_Msk, d - 4U) | FIELD_PREP(MPI_MISCR_SCKDLY_Msk, d - 1U);
	sys_write32(val, config->base + MPI_MISCR);

	sys_set_bits(config->base + MPI_CR, MPI_CR_EN);
	sys_set_bits(config->base + MPI_CR, MPI_CR_OPIE);

	ret = mr_write(config, MR8, MR8_BURST_WRAP_1K);
	if (ret < 0) {
		goto timeout;
	}

	while (dev_hz > lat->max_hz) {
		lat++;
	}
	r_lat = lat->w_lat * 2U;
	sys_write32(CCR_OPI(r_lat - 1U), config->base + MPI_HRCCR);
	sys_write32(CCR_OPI(lat->w_lat - 1U), config->base + MPI_HWCCR);
	sys_write32(FIELD_PREP(MPI_HCMDR_RCMD_Msk, OPSRAM_READ) |
			    FIELD_PREP(MPI_HCMDR_WCMD_Msk, OPSRAM_WRITE),
		    config->base + MPI_HCMDR);

	/* Fixed latency, read latency's code, drive strength half */
	sys_set_bits(config->base + MPI_DCR, MPI_DCR_FIXLAT);
	ret = mr_write(config, MR0, BIT(5) | (lat->mr0_rlc << 2) | 1U);
	if (ret == 0) {
		ret = mr_write(config, MR4, lat->mr4_wlc << 5);
	}
	if (ret < 0) {
		goto timeout;
	}

	ret = mr_read(config, MR1, lat->w_lat, &mr1);
	if (ret < 0) {
		goto timeout;
	}
	if (FIELD_GET(MR1_VENDOR_Msk, mr1) != MR1_VENDOR_APMEM) {
		LOG_ERR("no AP Memory PSRAM: MR1 %02x", mr1);
		return -ENODEV;
	}

	LOG_INF("%u KB at %u Hz, delay %u, latencies r%u w%u", (unsigned int)(config->size / 1024U),
		dev_hz, d, r_lat, lat->w_lat);
	return 0;

timeout:
	LOG_ERR("no answer from the PSRAM");
	return ret;
}

#define MEMC_SF32LB_PSRAM_DEFINE(n)                                                   \
	PINCTRL_DT_INST_DEFINE(n);                                                    \
	static const struct memc_sf32lb_psram_config memc_sf32lb_psram_config_##n = { \
		.base = DT_INST_REG_ADDR_BY_NAME(n, ctrl),                            \
		.mem = DT_INST_REG_ADDR_BY_NAME(n, nor),                              \
		.size = DT_INST_PROP(n, size) / 8U,                                   \
		.pcfg = PINCTRL_DT_INST_DEV_CONFIG_GET(n),                            \
		.clock = SF32LB_CLOCK_DT_INST_SPEC_GET(n),                            \
		.supply = DEVICE_DT_GET_OR_NULL(DT_INST_PHANDLE(n, vdd_supply)),      \
	};                                                                            \
	DEVICE_DT_INST_DEFINE(n, memc_sf32lb_psram_init, NULL, NULL,                  \
			      &memc_sf32lb_psram_config_##n, POST_KERNEL,             \
			      CONFIG_MEMC_SF32LB_PSRAM_INIT_PRIORITY, NULL);

DT_INST_FOREACH_STATUS_OKAY(MEMC_SF32LB_PSRAM_DEFINE)
