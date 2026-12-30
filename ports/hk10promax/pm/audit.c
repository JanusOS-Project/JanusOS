// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Collect the first hardware transitions in diagnostic builds.
 */

#include "audit.h"
#include "../../power.h"
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <soc.h>

LOG_MODULE_DECLARE(port, CONFIG_JANUS_PORT_LOG_LEVEL);

/* Record each stage once. Never format output with IRQs locked or
 * access PSRAM between memory suspend and memory resume. */
struct snapshot {
	uint32_t analog, adc;
	uint32_t at, ldo, buck, hp, csr, dll1, dll2, issr;
	uint32_t sys, ram, run_buck, run_ldo, psram_div, nand_div;
	uint32_t pe, ps, oe, out, oe1, out1, pad[45];
	uint32_t pbr[4], aon_cr1, aon_cr2, gpio_isr0;
};
static struct snapshot samples[PHASES];
static atomic_t captured;
static struct k_thread *idle_thread;
static uint32_t rejected_us, rejected_rate;
static atomic_t reported;

static void report(struct k_work *work)
{
	ARG_UNUSED(work);
	if (atomic_cas(&reported, 1, 2))
		LOG_WRN("timer rejected %u us at %u mHz", rejected_us, rejected_rate);
#if defined(CONFIG_INIT_STACKS) && defined(CONFIG_THREAD_STACK_INFO)
	if (idle_thread) {
		size_t unused;

		if (!k_thread_stack_space_get(idle_thread, &unused))
			LOG_INF("idle stack unused %u", (unsigned)unused);
	}
#endif
	for (int i = 0; i < PHASES; i++) {
		const struct snapshot *s = &samples[i];

		if (!atomic_test_and_clear_bit(&captured, i))
			continue;
		LOG_INF("phase %d at %u ldo %x buck %x hp %x csr %x dll %x %x issr %x", i, s->at,
			s->ldo, s->buck, s->hp, s->csr, s->dll1, s->dll2, s->issr);
		LOG_INF("phase %d sys %x ram %x run %x %x mpi %x %x", i, s->sys, s->ram,
			s->run_buck, s->run_ldo, s->psram_div, s->nand_div);
#ifdef CONFIG_SF32LB52X_DEEP_SLEEP
		if (i == ACTIVE) {
			uint16_t trims = sf32lb_rcc_sleep_trims();

			LOG_INF("supply trims s0 %u s1 %u", trims & 0xff, trims >> 8);
		}
#endif
		LOG_INF("phase %d bias %x %x oe %x %x out %x %x", i, s->pe, s->ps, s->oe, s->oe1,
			s->out, s->out1);
		LOG_INF("phase %d pbr %x %x %x %x aon %x %x isr0 %x", i, s->pbr[0], s->pbr[1],
			s->pbr[2], s->pbr[3], s->aon_cr1, s->aon_cr2, s->gpio_isr0);
		LOG_INF("phase %d analog %x reference %x", i, s->analog, s->adc);
		LOG_HEXDUMP_INF(s->pad, sizeof(s->pad), "PA00-44");
	}
}

static K_WORK_DEFINE(print_snapshot, report);

void pm_capture(enum phase phase)
{
	const PMUC_TypeDef *pm = (PMUC_TypeDef *)DT_REG_ADDR(DT_NODELABEL(pmuc));
	const RTC_TypeDef *rtc = (RTC_TypeDef *)DT_REG_ADDR(DT_NODELABEL(rtc));
	const HPSYS_RCC_TypeDef *rcc = (HPSYS_RCC_TypeDef *)DT_REG_ADDR(DT_NODELABEL(rcc));
	const GPIO1_TypeDef *gpio = (GPIO1_TypeDef *)DT_REG_ADDR(DT_NODELABEL(gpioa));
	const HPSYS_AON_TypeDef *aon = (HPSYS_AON_TypeDef *)DT_REG_ADDR(DT_NODELABEL(aon));
	uintptr_t base = DT_REG_ADDR_BY_NAME(DT_NODELABEL(pinctrl), pad_pa);
	struct snapshot *s = &samples[phase];

	if (s->at)
		return;
	s->at = k_uptime_get_32();
	s->analog = ((HPSYS_CFG_TypeDef *)DT_REG_ADDR(DT_NODELABEL(cfg)))->ANAU_CR;
	s->adc = ((GPADC_TypeDef *)DT_REG_ADDR(DT_NODELABEL(gpadc)))->ADC_CFG_REG1;
	s->sys = ((HPSYS_CFG_TypeDef *)DT_REG_ADDR(DT_NODELABEL(cfg)))->SYSCR;
	s->ram = ((HPSYS_CFG_TypeDef *)DT_REG_ADDR(DT_NODELABEL(cfg)))->ULPMCR;
	s->run_buck = pm->BUCK_VOUT;
	s->run_ldo = pm->HPSYS_VOUT;
	s->psram_div = ((MPI_TypeDef *)DT_REG_ADDR(DT_NODELABEL(mpi1)))->PSCLR;
	s->nand_div = ((MPI_TypeDef *)DT_REG_ADDR(DT_NODELABEL(mpi2)))->PSCLR;
	s->ldo = pm->PERI_LDO;
	s->buck = pm->BUCK_CR2;
	s->hp = pm->HPSYS_LDO;
	s->csr = rcc->CSR;
	s->dll1 = rcc->DLL1CR;
	s->dll2 = rcc->DLL2CR;
	s->issr = aon->ISSR;
	s->pe = rtc->PAWK1R;
	s->ps = rtc->PAWK2R;
	s->oe = gpio->DOER0;
	s->out = gpio->DOR0;
	s->oe1 = gpio->DOER1;
	s->out1 = gpio->DOR1;
	s->pbr[0] = rtc->PBR0R;
	s->pbr[1] = rtc->PBR1R;
	s->pbr[2] = rtc->PBR2R;
	s->pbr[3] = rtc->PBR3R;
	s->aon_cr1 = aon->CR1;
	s->aon_cr2 = aon->CR2;
	s->gpio_isr0 = gpio->ISR0;
	for (unsigned i = 0; i < ARRAY_SIZE(s->pad); i++)
		s->pad[i] = sys_read32(base + 4 * i);
	atomic_set_bit(&captured, phase);
	if (phase != ENTRY)
		k_work_submit(&print_snapshot);
}

void port_power_frame(void *unused)
{
	ARG_UNUSED(unused);
	pm_capture(FRAME);
}

void pm_audit_wake(const struct sf32lb_wake *wake)
{
	idle_thread = k_current_get();
	if (wake->deep)
		pm_capture(EXIT);
	if (!wake->armed && atomic_cas(&reported, 0, 1)) {
		rejected_rate = wake->rate_mhz;
		rejected_us = wake->planned_us;
		k_work_submit(&print_snapshot);
	}
}
