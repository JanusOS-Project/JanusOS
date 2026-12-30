// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Why the SF32LB52 started, for Zephyr's hwinfo, which has no driver of this SoC's. Its unique
 * ID is a cell of its eFuse, which Zephyr's generic hwinfo of an NVMEM cell gives
 * (zephyr,hwinfo-nvmem).
 *
 * Why it started, the PMU keeps, as the SiFli SDK's HAL_PMU_CheckBootMode() reads it: CR says
 * the HCPU came back from hibernation or shutdown (HIBER_EN) or from the PMU's reboot (REBOOT);
 * WSR says what woke it, a watchdog among them. Neither the boot ROM nor the original boot
 * loader clears them, and Zephyr's start does not touch them, so they are still there for the
 * image the boot loader starts. A power on clears them, and a reset of the Cortex-M33 alone
 * (Zephyr's sys_reboot()) does not set any, so that the two are not told apart: no cause at
 * all.
 */

#include <zephyr/devicetree.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/sys/sys_io.h>

#include <register.h>

#define PMUC_ADDR DT_REG_ADDR(DT_NODELABEL(pmuc))
#define CR_ADDR	  (PMUC_ADDR + offsetof(PMUC_TypeDef, CR))
#define WSR_ADDR  (PMUC_ADDR + offsetof(PMUC_TypeDef, WSR))
#define WCR_ADDR  (PMUC_ADDR + offsetof(PMUC_TypeDef, WCR))

#define WSR_WATCHDOG (PMUC_WSR_WDT1 | PMUC_WSR_WDT2 | PMUC_WSR_IWDT)

int z_impl_hwinfo_get_reset_cause(uint32_t *cause)
{
	uint32_t cr = sys_read32(CR_ADDR);
	uint32_t wsr = sys_read32(WSR_ADDR);
	uint32_t flags = 0;

	if (cr & PMUC_CR_REBOOT)
		flags |= RESET_SOFTWARE;
	/* By HIBER_EN alone, as HAL_PMU_CheckBootMode() tells a start out of power-off */
	if (cr & PMUC_CR_HIBER_EN)
		flags |= RESET_LOW_POWER_WAKE;
	if (wsr & WSR_WATCHDOG)
		flags |= RESET_WATCHDOG;
	if (wsr & PMUC_WSR_PWRKEY)
		flags |= RESET_PIN;
	if (wsr & PMUC_WSR_LOWBAT)
		flags |= RESET_BROWNOUT;

	*cause = flags;
	return 0;
}

/*
 * As HAL_PMU_CheckBootMode() does: the two flags of CR off, and each source WSR has written
 * back to WCR, which clears it.
 */
int z_impl_hwinfo_clear_reset_cause(void)
{
	sys_write32(sys_read32(CR_ADDR) & ~(PMUC_CR_REBOOT | PMUC_CR_HIBER_EN), CR_ADDR);
	sys_write32(sys_read32(WSR_ADDR), WCR_ADDR);
	return 0;
}

int z_impl_hwinfo_get_supported_reset_cause(uint32_t *supported)
{
	*supported = RESET_SOFTWARE | RESET_LOW_POWER_WAKE | RESET_WATCHDOG | RESET_PIN |
		     RESET_BROWNOUT;
	return 0;
}
