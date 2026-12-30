// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OPI PSRAM half sleep. The core is on its private SRAM stack with
 * interrupts masked. Keep the memory window and its timing intact.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <soc.h>

#define MPI	     ((MPI_TypeDef *)DT_REG_ADDR(DT_NODELABEL(mpi1)))
#define AON	     ((HPSYS_AON_TypeDef *)DT_REG_ADDR(DT_NODELABEL(aon)))
#define CMD_READ_MR  0x40U
#define CMD_WRITE_MR 0xc0U
#define HALF_SLEEP   0xf0U
#define VENDOR	     0x0dU
#define OPI	     (MPI_CCR1_IMODE | MPI_CCR1_ADMODE | MPI_CCR1_ADSIZE | MPI_CCR1_DMODE)

BUILD_ASSERT(DT_NODE_HAS_COMPAT(DT_NODELABEL(mpi1), sifli_sf32lb_mpi_psram));

/* Manual mode uses the same eight lines as the live AHB controller.
 * All register transfers are two bytes. The wake pulse is four bytes. */
static SF32LB_RETAIN int command(uint8_t op, uint8_t mr, uint8_t value)
{
	uint32_t latency = FIELD_GET(MPI_HRCCR_DCYC, MPI->HRCCR);
	uint32_t dummy = op == CMD_READ_MR ? latency / 2 : (op == CMD_WRITE_MR ? 0 : 7);

	MPI->SCR = MPI_SCR_TCFC;
	MPI->CCR1 = OPI | FIELD_PREP(MPI_CCR1_DCYC, dummy) |
		    (op == CMD_READ_MR ? 0 : MPI_CCR1_FMODE);
	MPI->DLR1 = op == 0 ? 3 : 1;
	if (op != CMD_READ_MR)
		MPI->DR = value;
	MPI->AR1 = mr;
	MPI->CMDR1 = op;
	for (unsigned int i = 0; i < 20000; i++) {
		if (MPI->SR & MPI_SR_TCF) {
			MPI->SCR = MPI_SCR_TCFC;
			return op == CMD_READ_MR ? (int)(MPI->DR & 0xff) : 0;
		}
	}
	return -EIO;
}

SF32LB_RETAIN int sf32lb_memory_suspend(uint32_t *context)
{
	int mr4, vendor;

	/* BUSY stays asserted in memory-mapped mode. Serialize the last
	 * AHB access and require a fresh manual MR1 completion before
	 * issuing a write. Never interrupt an autonomous transaction. */
	__DSB();
	if ((MPI->CR & (MPI_CR_EN | MPI_CR_OPIE | MPI_CR_DMAE | MPI_CR_CMD2E | MPI_CR_ABORT |
			MPI_CR_PREFE | MPI_CR_AHBDIS)) != (MPI_CR_EN | MPI_CR_OPIE) ||
	    !(MPI->DCR & MPI_DCR_FIXLAT))
		return -EBUSY;
	vendor = command(CMD_READ_MR, 1, 0);
	if (vendor < 0 || (vendor & 31) != VENDOR)
		return -ENODEV;
	mr4 = command(CMD_READ_MR, 4, 0);
	if (mr4 < 0 || (mr4 & 7))
		return -ENOTSUP;
	*context = mr4;
	if (command(CMD_WRITE_MR, 4, mr4 | BIT(3)))
		return -EIO;
	return command(CMD_WRITE_MR, 6, HALF_SLEEP);
}

SF32LB_RETAIN int sf32lb_memory_resume(uint32_t context)
{
	uint32_t previous, edges = 0;

	if (command(0, 0, 0))
		return -EIO;
	/* Seven edges allow at least 150 us at up to 33.5 kHz even if
	 * the first edge is immediate. SysTick is stopped here. */
	previous = AON->GTIMR;
	for (uint32_t n = 0; n < 200000; n++) {
		uint32_t now = AON->GTIMR;

		/* A stale first read followed by resynchronization is one
		 * observed edge, regardless of the apparent counter jump. */
		if (now == previous)
			continue;
		previous = now;
		if (++edges >= 7) {
			if (command(CMD_WRITE_MR, 4, context))
				return -EIO;
			return command(CMD_READ_MR, 4, 0) == (int)context ? 0 : -EIO;
		}
	}
	return -ETIMEDOUT;
}

#ifdef CONFIG_SF32LB52X_DVFS
#define OPI_TABLE Z_GENERIC_SECTION(.sf32lb_pm.rodata)
#include "sf32lb_opi.h"

/* Save the mode bits that are independent of the clock. The memory must
 * stay awake throughout the change. The caller owns the private SRAM stack. */
SF32LB_RETAIN int sf32lb_memory_prepare(uint32_t *context)
{
	int mr0, mr4, vendor;

	__DSB();
	if ((MPI->CR & (MPI_CR_EN | MPI_CR_OPIE | MPI_CR_DMAE | MPI_CR_CMD2E | MPI_CR_ABORT |
			MPI_CR_PREFE | MPI_CR_AHBDIS)) != (MPI_CR_EN | MPI_CR_OPIE) ||
	    !(MPI->DCR & MPI_DCR_FIXLAT) || MPI->PSCLR != 1U)
		return -EBUSY;
	vendor = command(CMD_READ_MR, 1, 0);
	if (vendor < 0 || (vendor & 31) != VENDOR)
		return -ENODEV;
	mr0 = command(CMD_READ_MR, 0, 0);
	mr4 = command(CMD_READ_MR, 4, 0);
	if (mr0 < 0 || mr4 < 0 || !(mr0 & BIT(5)) || (mr4 & 7))
		return -ENOTSUP;
	*context = (uint32_t)mr0 | ((uint32_t)mr4 << 8);
	return 0;
}

static SF32LB_RETAIN int calibrate_delay(uint32_t mhz)
{
	uint32_t start, taps, status;

	MPI->PSCLR = 2U;
	MPI->MISCR &= ~MPI_MISCR_SCKINV;
	MPI->CALCR |= MPI_CALCR_EN;
	/* SysTick runs with a long reload during the transition. Leave the
	 * delay line undisturbed for 20 us before polling across domains. */
	start = SysTick->VAL;
	for (uint32_t n = 0; n < 10000U; n++) {
		if (start - SysTick->VAL >= mhz * 20U)
			break;
	}
	if (start - SysTick->VAL < mhz * 20U) {
		MPI->CALCR &= ~MPI_CALCR_EN;
		MPI->PSCLR = 1U;
		return -ETIMEDOUT;
	}
	for (uint32_t n = 0; n < 20000U; n++) {
		if (MPI->CALCR & MPI_CALCR_DONE)
			break;
	}
	status = MPI->CALCR;
	MPI->CALCR &= ~MPI_CALCR_EN;
	MPI->PSCLR = 1U;
	taps = FIELD_GET(MPI_CALCR_DELAY, status);
	if (!(status & MPI_CALCR_DONE) || taps < 4U)
		return -EIO;
	MPI->MISCR = (MPI->MISCR & ~(MPI_MISCR_DQSDLY | MPI_MISCR_SCKDLY)) |
		     FIELD_PREP(MPI_MISCR_DQSDLY, taps - 4U) |
		     FIELD_PREP(MPI_MISCR_SCKDLY, taps - 1U);
	return 0;
}

SF32LB_RETAIN int sf32lb_memory_retime(uint32_t context, uint32_t parent, uint32_t cpu_mhz)
{
	const struct cs_timing *cs = s_cs_timing;
	const struct latency *lat = s_latency;
	uint32_t hz = parent / 2U;
	uint8_t mr0, mr4;
	int vendor;

	if (hz != MHZ(24) && hz != MHZ(120) && hz != MHZ(144))
		return -EINVAL;
	while (hz > cs->max_hz)
		cs++;
	while (hz > lat->max_hz)
		lat++;

	if (calibrate_delay(cpu_mhz))
		return -EIO;
	MPI->DCR = (MPI->DCR & ~(MPI_DCR_CSLMAX | MPI_DCR_CSHMIN | MPI_DCR_TRCMIN)) |
		   FIELD_PREP(MPI_DCR_CSLMAX, cs->cslmax) | FIELD_PREP(MPI_DCR_CSHMIN, cs->cshmin) |
		   FIELD_PREP(MPI_DCR_TRCMIN, cs->trcmin);
	MPI->HRCCR = (MPI->HRCCR & ~MPI_HRCCR_DCYC) |
		     FIELD_PREP(MPI_HRCCR_DCYC, 2U * lat->w_lat - 1U);
	MPI->HWCCR = (MPI->HWCCR & ~MPI_HWCCR_DCYC) | FIELD_PREP(MPI_HWCCR_DCYC, lat->w_lat - 1U);
	mr0 = (context & ~GENMASK(4, 2)) | (lat->mr0_rlc << 2);
	mr4 = ((context >> 8) & ~GENMASK(7, 5)) | (lat->mr4_wlc << 5);
	if (command(CMD_WRITE_MR, 0, mr0) || command(CMD_WRITE_MR, 4, mr4))
		return -EIO;
	vendor = command(CMD_READ_MR, 1, 0);
	if (vendor < 0 || (vendor & 31) != VENDOR || command(CMD_READ_MR, 0, 0) != mr0 ||
	    command(CMD_READ_MR, 4, 0) != mr4)
		return -EIO;
	return 0;
}
#endif
