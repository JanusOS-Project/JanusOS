// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Verify SF32LB52x retained wake-pin routing and RTC PBR pad control
 * against RAM-backed register blocks on QEMU.
 */

#include <cmsis_core.h>
#include <sf32lb52x/hpsys_aon.h>
#include <sf32lb52x/hpsys_pinmux.h>
#include <sf32lb52x/rtc.h>
#include "sf32lb52x/pm_pins.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(bool ok, int line)
{
	if (!ok) {
		printf("wake_pins failure at %d\n", line);
		failures++;
	}
}

#define CHECK(ok) check((ok), __LINE__)

static void test_pa26_pbr_arm_and_restore(void)
{
	HPSYS_AON_TypeDef aon;
	RTC_TypeDef rtc;
	uint32_t pad_pa[45];
	uint32_t pins = 0;
	uint32_t saved[SF32LB_WAKE_PBR_LAST + 1U] = { 0 };
	uint32_t keep = RTC_PBR0R_OUT_Msk | RTC_PBR0R_DS0_Msk | RTC_PBR0R_SEL_CLK_RTC;
	uint32_t orig = keep | RTC_PBR0R_OE_Msk | RTC_PBR0R_PE_Msk | RTC_PBR0R_PS_Msk;

	memset(&aon, 0, sizeof(aon));
	memset(&rtc, 0, sizeof(rtc));
	memset(pad_pa, 0, sizeof(pad_pa));

	rtc.PBR0R = 0x11110000U;
	rtc.PBR1R = 0x22220000U;
	rtc.PBR2R = orig;
	rtc.PBR3R = 0x44440000U;

	/* PA26 (crown): no internal pull, falling edge. */
	pad_pa[26] = 0U;
	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 26U, true,
				      false) == 0);
	CHECK(pins == (1U << 2));
	CHECK(rtc.PBR2R == (keep | RTC_PBR0R_IE_Msk));
	CHECK(((aon.CR1 >> 6) & 7U) == 3U);
	CHECK(aon.WCR == (HPSYS_AON_WCR_AON | ((1U << 2) << HPSYS_AON_WER_PIN0_Pos)));
	CHECK(rtc.PBR0R == 0x11110000U && rtc.PBR1R == 0x22220000U && rtc.PBR3R == 0x44440000U);

	/* Re-arm PA26 with pull-up and both edges: updates PBR2R without losing saved state. */
	pad_pa[26] = HPSYS_PINMUX_PAD_PA00_PE_Msk | HPSYS_PINMUX_PAD_PA00_PS_Msk;
	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 26U, true,
				      true) == 0);
	CHECK(rtc.PBR2R == (keep | RTC_PBR0R_IE_Msk | RTC_PBR0R_PE_Msk | RTC_PBR0R_PS_Msk));
	CHECK(((aon.CR1 >> 6) & 7U) == 4U);

	/* Re-arm PA26 with pull-down and rising edge. */
	pad_pa[26] = HPSYS_PINMUX_PAD_PA00_PE_Msk;
	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 26U, false,
				      true) == 0);
	CHECK(rtc.PBR2R == (keep | RTC_PBR0R_IE_Msk | RTC_PBR0R_PE_Msk));
	CHECK(((aon.CR1 >> 6) & 7U) == 2U);

	/* Disarm PA26: restores original OE/IE/PE/PS while preserving other bits. */
	aon.WCR = 0U;
	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 26U, false,
				      false) == 0);
	CHECK(pins == 0U);
	CHECK(rtc.PBR2R == orig);
	CHECK(aon.WCR == (HPSYS_AON_WCR_AON | ((1U << 2) << HPSYS_AON_WER_PIN0_Pos)));

	/* Disarming an unarmed pin leaves PBR2R and WCR untouched. */
	rtc.PBR2R = 0x55550000U;
	aon.WCR = 0U;
	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 26U, false,
				      false) == 0);
	CHECK(rtc.PBR2R == 0x55550000U);
	CHECK(aon.WCR == 0U);
}

static void test_pa34_leaves_pbr_untouched(void)
{
	HPSYS_AON_TypeDef aon;
	RTC_TypeDef rtc;
	uint32_t pad_pa[45];
	uint32_t pins = 0;
	uint32_t saved[SF32LB_WAKE_PBR_LAST + 1U] = { 0 };

	memset(&aon, 0, sizeof(aon));
	memset(&rtc, 0, sizeof(rtc));
	memset(pad_pa, 0, sizeof(pad_pa));

	rtc.PBR0R = 0xa0000002U;
	rtc.PBR1R = 0xb0000002U;
	rtc.PBR2R = 0xc0000002U;
	rtc.PBR3R = 0xd0000002U;
	pad_pa[34] = HPSYS_PINMUX_PAD_PA00_PE_Msk | HPSYS_PINMUX_PAD_PA00_PS_Msk;

	/* PA34 (down key) is AON PIN10 -> CR2 bits 6..8; must not touch PBR0R..PBR3R. */
	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 34U, false,
				      true) == 0);
	CHECK(pins == (1U << 10));
	CHECK(((aon.CR2 >> 6) & 7U) == 2U);
	CHECK(rtc.PBR0R == 0xa0000002U && rtc.PBR1R == 0xb0000002U && rtc.PBR2R == 0xc0000002U &&
	      rtc.PBR3R == 0xd0000002U);

	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 34U, false,
				      false) == 0);
	CHECK(pins == 0U);
	CHECK(rtc.PBR0R == 0xa0000002U && rtc.PBR1R == 0xb0000002U && rtc.PBR2R == 0xc0000002U &&
	      rtc.PBR3R == 0xd0000002U);
}

static void test_all_pbr_pins_and_bounds(void)
{
	HPSYS_AON_TypeDef aon;
	RTC_TypeDef rtc;
	uint32_t pad_pa[45];
	uint32_t pins = 0;
	uint32_t saved[SF32LB_WAKE_PBR_LAST + 1U] = { 0 };
	uint32_t initial[4] = {
		0x00000000U,
		RTC_PBR0R_OE_Msk,
		RTC_PBR0R_PE_Msk,
		RTC_PBR0R_OE_Msk | RTC_PBR0R_PE_Msk | RTC_PBR0R_PS_Msk,
	};

	memset(&aon, 0, sizeof(aon));
	memset(&rtc, 0, sizeof(rtc));
	memset(pad_pa, 0, sizeof(pad_pa));

	rtc.PBR0R = initial[0];
	rtc.PBR1R = initial[1];
	rtc.PBR2R = initial[2];
	rtc.PBR3R = initial[3];

	pad_pa[24] = 0U;
	pad_pa[25] = HPSYS_PINMUX_PAD_PA00_PE_Msk;
	pad_pa[26] = HPSYS_PINMUX_PAD_PA00_PE_Msk | HPSYS_PINMUX_PAD_PA00_PS_Msk;
	pad_pa[27] = 0U;

	for (unsigned int i = 0U; i < 4U; i++) {
		CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 24U + i,
					      true, false) == 0);
	}
	CHECK(rtc.PBR0R == RTC_PBR0R_IE_Msk);
	CHECK(rtc.PBR1R == (RTC_PBR0R_IE_Msk | RTC_PBR0R_PE_Msk));
	CHECK(rtc.PBR2R == (RTC_PBR0R_IE_Msk | RTC_PBR0R_PE_Msk | RTC_PBR0R_PS_Msk));
	CHECK(rtc.PBR3R == RTC_PBR0R_IE_Msk);

	for (unsigned int i = 4U; i > 0U; i--) {
		CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved,
					      24U + i - 1U, false, false) == 0);
	}
	CHECK(pins == 0U);
	CHECK(rtc.PBR0R == initial[0] && rtc.PBR1R == initial[1] && rtc.PBR2R == initial[2] &&
	      rtc.PBR3R == initial[3]);

	/* Invalid pins reject enabling and ignore disabling. */
	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 23U, true,
				      false) == -ENOTSUP);
	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 45U, false,
				      true) == -ENOTSUP);
	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 23U, false,
				      false) == 0);
	CHECK(sf32lb_pm_pin_configure(&aon, &rtc, (uintptr_t)pad_pa, &pins, saved, 45U, false,
				      false) == 0);

	/* Shared poweroff helper ignores non-PBR AON indices. */
	sf32lb_pbr_enable_input(&rtc, (uintptr_t)pad_pa, 4U);
	CHECK(rtc.PBR0R == initial[0] && rtc.PBR1R == initial[1] && rtc.PBR2R == initial[2] &&
	      rtc.PBR3R == initial[3]);
}

int main(void)
{
	test_pa26_pbr_arm_and_restore();
	test_pa34_leaves_pbr_untouched();
	test_all_pbr_pins_and_bounds();
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
	return 0;
}
