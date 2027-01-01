// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * "probe pins" and "probe chip" (ram_probe.c): what an SF32LB52x's registers say of the watch it
 * is in. Nothing is written, and the eFuse, which has the watch's unique ID, is not read.
 */
#include "../main/ram_probe.h"

#include <zephyr/arch/cpu.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/dt-bindings/clock/sf32lb52x-clocks.h>
#include <zephyr/sys/util.h>

#include <register.h>

#define PADS	 45U
#define PAD_MUX	 DT_REG_ADDR_BY_NAME(DT_NODELABEL(pinctrl), pad_pa)
#define GPIO_AT	 DT_REG_ADDR(DT_NODELABEL(gpioa))
#define GPIO_TOP (offsetof(GPIO1_TypeDef, DIR1) - offsetof(GPIO1_TypeDef, DIR0))

#define RCC  ((const HPSYS_RCC_TypeDef *)DT_REG_ADDR(DT_NODELABEL(rcc)))
#define CFG  ((const HPSYS_CFG_TypeDef *)DT_REG_ADDR(DT_NODELABEL(cfg)))
#define PM   ((const PMUC_TypeDef *)DT_REG_ADDR(DT_NODELABEL(pmuc)))
#define MPI1 ((const MPI_TypeDef *)DT_REG_ADDR(DT_NODELABEL(mpi1)))

/* A pad's register: the fields are at the same place in each, but for PA39 to PA42's drive */
#define MUX_FSEL  GENMASK(3, 0)
#define MUX_PE	  BIT(4)
#define MUX_PS	  BIT(5)
#define MUX_IE	  BIT(6)
#define MUX_DRIVE GENMASK(10, 9)

static uint32_t gpio_bit(size_t reg, uint32_t pad)
{
	return (sys_read32(GPIO_AT + reg + pad / 32U * GPIO_TOP) >> (pad % 32U)) & 1U;
}

/* 46 lines: each has to stay under 42 characters to fit the shell's 2048 */
int probe_pins(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "PA reg  fn pull drive ie, GPIO: out/level");
	for (uint32_t pad = 0; pad < PADS; pad++) {
		uint32_t mux = sys_read32(PAD_MUX + 4U * pad);
		uint32_t fsel = FIELD_GET(MUX_FSEL, mux);
		const char *pull = !(mux & MUX_PE) ? "--" : (mux & MUX_PS) ? "up" : "dn";
		const char *ie = (mux & MUX_IE) ? "ie" : "--";
		uint32_t drive = FIELD_GET(MUX_DRIVE, mux);
		bool driven;
		char out, in;

		if (fsel != 0U) {
			shell_print(sh, "%02u %04x f%u %s d%u %s", pad, mux, fsel, pull, drive, ie);
			continue;
		}
		driven = gpio_bit(offsetof(GPIO1_TypeDef, DOER0), pad);
		out = gpio_bit(offsetof(GPIO1_TypeDef, DOR0), pad) ? '1' : '0';
		in = gpio_bit(offsetof(GPIO1_TypeDef, DIR0), pad) ? '1' : '0';
		shell_print(sh, "%02u %04x f0 %s d%u %s %s%c l%c", pad, mux, pull, drive, ie,
			    driven ? "out" : "in", driven ? out : ' ', (mux & MUX_IE) ? in : '-');
	}
	return 0;
}

/* The package's memory by its ID, as SiFli's boot loader has it (SiFli-SDK, board_psram.c) */
static const char *package(uint32_t pid)
{
	static const char *const sip[] = {
		"Puya flash",
		"GigaDevice flash",
		"PSRAM APS 128 Mbit, 16 MB, Xccela",
		"PSRAM APS 64 Mbit, 8 MB, Xccela",
		"PSRAM APS 32 Mbit, 4 MB, legacy OPI",
		"PSRAM APS 16 Mbit, 2 MB, QSPI",
		"PSRAM Winbond, 8 MB or more, HyperBus",
		"no memory",
	};

	return sip[pid & 7U];
}

/* How MPI1 was set up, by JBM or by who started it */
static const char *psram_mode(void)
{
	uint32_t dcr = MPI1->DCR;

	if (dcr & MPI_DCR_HYPER)
		return "HyperBus";
	if (dcr & MPI_DCR_XLEGACY)
		return "legacy OPI";
	return (MPI1->CR & MPI_CR_OPIE) ? "Xccela OPI" : "QSPI";
}

static uint32_t rate(uint16_t id)
{
	const struct sf32lb_clock_dt_spec clock = {
		.dev = DEVICE_DT_GET(DT_NODELABEL(rcc_clk)),
		.id = id,
	};
	uint32_t hz = 0;

	if (!sf32lb_clock_is_ready_dt(&clock) || sf32lb_clock_control_get_rate_dt(&clock, &hz))
		return 0;
	return hz;
}

static void supplies(const struct shell *sh)
{
	uint32_t ldo = PM->PERI_LDO;

	shell_print(sh, "PERI_LDO %08x: 1V8 %s code %u, 3V3 LDO2 %s code %u, 3V3 LDO3 %s code %u",
		    ldo, (ldo & PMUC_PERI_LDO_EN_LDO18) ? "on" : "off",
		    (unsigned int)FIELD_GET(PMUC_PERI_LDO_LDO18_VREF_SEL_Msk, ldo),
		    (ldo & PMUC_PERI_LDO_EN_VDD33_LDO2) ? "on" : "off",
		    (unsigned int)FIELD_GET(PMUC_PERI_LDO_VDD33_LDO2_SET_VOUT_Msk, ldo),
		    (ldo & PMUC_PERI_LDO_EN_VDD33_LDO3) ? "on" : "off",
		    (unsigned int)FIELD_GET(PMUC_PERI_LDO_VDD33_LDO3_SET_VOUT_Msk, ldo));
	shell_print(sh, "buck CR1 %08x CR2 %08x VOUT %08x: %s", PM->BUCK_CR1, PM->BUCK_CR2,
		    PM->BUCK_VOUT, (PM->BUCK_CR1 & PMUC_BUCK_CR1_EN) ? "on" : "off");
	shell_print(sh, "HPSYS_LDO %08x VOUT %08x, LPSYS_LDO %08x VOUT %08x", PM->HPSYS_LDO,
		    PM->HPSYS_VOUT, PM->LPSYS_LDO, PM->LPSYS_VOUT);
	shell_print(sh, "AON_LDO %08x VRET %08x, SYSCR %08x ULPMCR %08x", PM->AON_LDO, PM->VRET_CR,
		    CFG->SYSCR, CFG->ULPMCR);
}

int probe_chip(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t idr = CFG->IDR, mpi = rate(SF32LB52X_CLOCK_MPI1);

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "IDR %08x: series %02x chip %02x package %02x revision %02x", idr,
		    (unsigned int)FIELD_GET(HPSYS_CFG_IDR_SID_Msk, idr),
		    (unsigned int)FIELD_GET(HPSYS_CFG_IDR_CID_Msk, idr),
		    (unsigned int)FIELD_GET(HPSYS_CFG_IDR_PID_Msk, idr),
		    (unsigned int)FIELD_GET(HPSYS_CFG_IDR_REVID_Msk, idr));
	shell_print(sh, "package: %s", package(FIELD_GET(HPSYS_CFG_IDR_PID_Msk, idr)));
	shell_print(sh, "MPI1: %s, clock %u Hz / %u", psram_mode(), mpi, MPI1->PSCLR);
	shell_print(sh, "MPI1 CR %08x DCR %08x MISCR %08x", MPI1->CR, MPI1->DCR, MPI1->MISCR);
	shell_print(sh, "MPI1 HCMDR %08x HRCCR %08x HWCCR %08x", MPI1->HCMDR, MPI1->HRCCR,
		    MPI1->HWCCR);
	shell_print(sh, "HCPU %u Hz, MPI2 %u Hz", rate(SF32LB_CLOCK_HCPU),
		    rate(SF32LB52X_CLOCK_MPI2));
	shell_print(sh, "RCC CSR %08x CFGR %08x DLL1 %08x DLL2 %08x", RCC->CSR, RCC->CFGR,
		    RCC->DLL1CR, RCC->DLL2CR);
	shell_print(sh, "RCC ENR1 %08x ENR2 %08x", RCC->ENR1, RCC->ENR2);
	supplies(sh);
	return 0;
}
