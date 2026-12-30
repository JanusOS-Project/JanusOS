// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Exercise the Zephyr RTC API against the reset and running states of SF32LB.
 */
#include <zephyr/device.h>
#include <zephyr/drivers/rtc.h>
#ifdef CONFIG_SYSTEM_CLOCK_HW_CYCLES_PER_SEC_RUNTIME_UPDATE
#include <zephyr/drivers/timer/system_timer.h>
#endif
#include <zephyr/kernel.h>
#include <register.h>
#include <stdlib.h>
#include <stdio.h>

#define CLOCK	DEVICE_DT_GET(DT_NODELABEL(rtc_chip))
#define RTC_REG ((RTC_TypeDef *)DT_REG_ADDR(DT_NODELABEL(rtc_chip)))
#define MIRROR	((HPSYS_CFG_TypeDef *)DT_REG_ADDR(DT_NODELABEL(rtc_cfg)))

static int failures;

static void check(bool ok, int line)
{
	if (!ok) {
		printf("RTC failure at %d\n", line);
		failures++;
	}
}

#define CHECK(ok) check((ok), __LINE__)

static void calendar(void)
{
	struct rtc_time now;
	struct rtc_time sunday = {
		.tm_year = 124,
		.tm_mon = 1,
		.tm_mday = 4,
		.tm_wday = 0,
		.tm_hour = 21,
		.tm_min = 59,
		.tm_sec = 59,
		.tm_nsec = 750000000,
	};

	/* The never-set calendar looks like midnight with a valid month and day. */
	RTC_REG->ISR = RTC_ISR_ALRMWF | RTC_ISR_WUTWF;
	MIRROR->RTC_TR = 0;
	MIRROR->RTC_DR = 0x2101;
	CHECK(rtc_get_time(CLOCK, &now) == -ENODATA);

	/* An oscillator which does not acknowledge init must not strand the boot thread. */
	RTC_REG->BKP0R = 0x1248;
	RTC_REG->ISR |= RTC_ISR_SHPF;
	CHECK(rtc_set_time(CLOCK, &sunday) == -EBUSY);
	RTC_REG->ISR &= ~RTC_ISR_SHPF;
	CHECK(rtc_set_time(CLOCK, &sunday) == -ETIMEDOUT);
	CHECK(!(RTC_REG->ISR & RTC_ISR_INIT));
	CHECK(RTC_REG->DR == 0 && RTC_REG->TR == 0);
	RTC_REG->ISR |= RTC_ISR_INITF;
	CHECK(rtc_set_time(CLOCK, &sunday) == -ETIMEDOUT);
	CHECK(!(RTC_REG->ISR & RTC_ISR_INIT));

	/* Acknowledge init with shadow bypassed, then emulate a synchronized mirror. */
	RTC_REG->CR = RTC_CR_BYPSHAD;
	CHECK(!rtc_set_time(CLOCK, &sunday));
	CHECK(FIELD_GET(RTC_TR_SS_Msk, RTC_REG->TR) == 192);
	CHECK(RTC_REG->SHIFTR == (RTC_SHIFTR_ADD1S | 64U));
	RTC_REG->SHIFTR = 0;
	CHECK(FIELD_GET(RTC_DR_WD_Msk, RTC_REG->DR) == 7);
	RTC_REG->ISR = RTC_ISR_INITS | RTC_ISR_RSF;
	RTC_REG->CR = 0;
	MIRROR->RTC_TR = RTC_REG->TR;
	MIRROR->RTC_DR = RTC_REG->DR;
	CHECK(!rtc_get_time(CLOCK, &now));
	CHECK(now.tm_year == 124 && now.tm_mon == 1 && now.tm_mday == 4 && now.tm_wday == 0);
	CHECK(now.tm_hour == 21 && now.tm_min == 59 && now.tm_sec == 59 &&
	      now.tm_nsec == 750000000);
	MIRROR->RTC_DR |= RTC_DR_ERR;
	CHECK(rtc_get_time(CLOCK, &now) == -EIO);
	MIRROR->RTC_DR = RTC_REG->DR;
	for (unsigned int i = 0; i < 256; i++) {
		MIRROR->RTC_TR = i;
		CHECK(!rtc_get_time(CLOCK, &now));
		CHECK(now.tm_nsec == (int)i * 3906250);
	}
	CHECK(RTC_REG->BKP0R == 0x1248);
}

/* The fractional shift can advance the calendar before the second
 * boundary. The system mirror then counts up to zero in ten bits. */
static void shifted_time(void)
{
	struct rtc_time now;
	uint32_t friday = (0x24U << RTC_DR_YU_Pos) | (3U << RTC_DR_MU_Pos) | (5U << RTC_DR_WD_Pos) |
			  1U;

	MIRROR->RTC_DR = friday;
	RTC_REG->ISR |= RTC_ISR_SHPF;
	MIRROR->RTC_TR = 1;
	CHECK(rtc_get_time(CLOCK, &now) == -EBUSY);
	RTC_REG->ISR &= ~RTC_ISR_SHPF;
	/* At midnight on March 1, borrow across the leap day. */
	for (unsigned int i = 1; i < 256; ++i) {
		MIRROR->RTC_TR = 1024 - i;
		CHECK(!rtc_get_time(CLOCK, &now));
		CHECK(now.tm_year == 124 && now.tm_mon == 1 && now.tm_mday == 29 &&
		      now.tm_wday == 4 && now.tm_hour == 23 && now.tm_min == 59 &&
		      now.tm_sec == 59 && now.tm_nsec == (int)(256 - i) * 3906250);
	}
	MIRROR->RTC_TR = 0;
	CHECK(!rtc_get_time(CLOCK, &now));
	CHECK(now.tm_mon == 2 && now.tm_mday == 1 && !now.tm_sec && !now.tm_nsec);

	MIRROR->RTC_TR = (1U << RTC_TR_MNU_Pos) | 1023U;
	CHECK(!rtc_get_time(CLOCK, &now));
	CHECK(now.tm_mday == 1 && now.tm_min == 0 && now.tm_sec == 59 && now.tm_nsec == 996093750);
	MIRROR->RTC_TR = (0x55U << RTC_TR_SU_Pos) | 1023U;
	CHECK(!rtc_get_time(CLOCK, &now));
	CHECK(now.tm_sec == 54 && now.tm_nsec == 996093750);

	MIRROR->RTC_TR = 1023;
	MIRROR->RTC_DR = (0x23U << RTC_DR_YU_Pos) | (3U << RTC_DR_MU_Pos) | (3U << RTC_DR_WD_Pos) |
			 1U;
	CHECK(!rtc_get_time(CLOCK, &now));
	CHECK(now.tm_mon == 1 && now.tm_mday == 28 && now.tm_wday == 2);
	MIRROR->RTC_DR = (0x23U << RTC_DR_YU_Pos) | (1U << RTC_DR_MU_Pos) | (7U << RTC_DR_WD_Pos) |
			 1U;
	CHECK(!rtc_get_time(CLOCK, &now));
	CHECK(now.tm_year == 122 && now.tm_mon == 11 && now.tm_mday == 31 && now.tm_wday == 6);
	/* Invalid phases must not alias the following second. */
	MIRROR->RTC_TR = 256;
	CHECK(rtc_get_time(CLOCK, &now) == -EIO);
	MIRROR->RTC_TR = 768;
	CHECK(rtc_get_time(CLOCK, &now) == -EIO);
	MIRROR->RTC_TR = 1023;
	MIRROR->RTC_DR = 0;
	CHECK(rtc_get_time(CLOCK, &now) == -EIO);
	MIRROR->RTC_DR = RTC_REG->DR;
	MIRROR->RTC_TR = 0;
	CHECK(RTC_REG->BKP0R == 0x1248);
}

#ifdef CONFIG_RTC_CALIBRATION
/* A shift took effect as the driver waited for init mode */
static void shift_late(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	MIRROR->RTC_TR = 1024 - 40;
	RTC_REG->ISR |= RTC_ISR_INITF;
}

static K_TIMER_DEFINE(late_shift, shift_late, NULL);

/*
 * Leaving init loads the calendar from the direct registers. In deep sleep they stay behind: the
 * driver must write the time of the mirror, whatever they hold, with every fraction of a second.
 */
static void keep_calendar(void)
{
	const uint32_t behind = (0x12U << RTC_TR_HU_Pos) | (0x15U << RTC_TR_MNU_Pos) |
				(0x44U << RTC_TR_SU_Pos) | 230U;
	const uint32_t now = (0x12U << RTC_TR_HU_Pos) | (0x15U << RTC_TR_MNU_Pos) |
			     (0x53U << RTC_TR_SU_Pos);
	const uint32_t today = (0x26U << RTC_DR_YU_Pos) | (0x12U << RTC_DR_MU_Pos) |
			       (0x24U << RTC_DR_DU_Pos) | (4U << RTC_DR_WD_Pos);
	uint32_t dr = RTC_REG->DR;

	MIRROR->RTC_DR = today;
	for (unsigned int phase = 0; phase < 1024; phase++) {
		uint32_t shift = phase ? RTC_SHIFTR_ADD1S | (256U - phase) : 0U;

		/* SHPF may already be clear while the counter goes up to zero after a shift. The
		 * next second has begun early then, and the rest of the shift is kept. */
		if (phase == 256U)
			phase = 1024U - 255U;
		if (phase > 256U)
			shift = 1024U - phase;
		MIRROR->RTC_TR = now | phase;
		RTC_REG->TR = behind;
		RTC_REG->DR = dr;
		RTC_REG->SHIFTR = 0;
		CHECK(!rtc_set_calibration(CLOCK, (int32_t)phase * 4000));
		CHECK(RTC_REG->SHIFTR == shift);
		CHECK(RTC_REG->TR == (now | phase) && RTC_REG->DR == today);
		CHECK(RTC_REG->BKP0R == 0x1248);
	}

	/* RSF does not come, and a shift comes late. The fraction is restored all the same. */
	RTC_REG->CR = 0;
	RTC_REG->ISR = RTC_ISR_INITS;
	RTC_REG->SHIFTR = 0;
	k_timer_start(&late_shift, K_MSEC(2), K_NO_WAIT);
	CHECK(rtc_set_calibration(CLOCK, 500000) == -ETIMEDOUT);
	CHECK(!(RTC_REG->ISR & RTC_ISR_INIT));
	CHECK(RTC_REG->TR == 1024U - 40U && RTC_REG->SHIFTR == 40U);

	RTC_REG->CR = RTC_CR_BYPSHAD;
	RTC_REG->ISR |= RTC_ISR_INITF;
	MIRROR->RTC_TR = 0;
	MIRROR->RTC_DR = dr;
	RTC_REG->TR = 0;
	RTC_REG->DR = dr;
}

static void calibrate(void)
{
	const uint32_t rates[] = { 7000000, 9315274, 9800000, 13000000 };
	int32_t ppb;

	CHECK(!rtc_get_calibration(CLOCK, &ppb) && ppb == 0);
	CHECK(!rtc_set_calibration(CLOCK, 0));
	MIRROR->RTC_TR = 0;
	CHECK(rtc_set_calibration(CLOCK, 1000000) == -ETIMEDOUT);
	CHECK(!(RTC_REG->ISR & RTC_ISR_INIT));
	CHECK(!rtc_get_calibration(CLOCK, &ppb) && ppb == 0);
	RTC_REG->ISR |= RTC_ISR_INITF;
	RTC_REG->CR = RTC_CR_BYPSHAD;
	MIRROR->RTC_DR |= RTC_DR_ERR;
	CHECK(rtc_set_calibration(CLOCK, 1000000) == -EIO);
	CHECK(!(RTC_REG->ISR & RTC_ISR_INIT));
	CHECK(!rtc_get_calibration(CLOCK, &ppb) && ppb == 0);
	MIRROR->RTC_DR = RTC_REG->DR;
	for (unsigned int i = 0; i < ARRAY_SIZE(rates); i++) {
		uint32_t nhz =
			DIV_ROUND_CLOSEST((int64_t)rates[i] * 1000000U, CONFIG_RTC_SF32LB_LRC_HZ);
		int32_t expected = rtc_calibration_from_frequency(nhz);
		uint32_t scaled = DIV_ROUND_CLOSEST((int32_t)rates[i] * 64, 1000);

		CHECK(!rtc_set_calibration(CLOCK, expected));
		CHECK(!rtc_get_calibration(CLOCK, &ppb));
		CHECK(abs(ppb - expected) < 2000);
		CHECK(RTC_REG->PSCLR == (scaled << RTC_PSCLR_DIVA_FRAC_Pos | 256U));
		CHECK(RTC_REG->TR == 0 && RTC_REG->BKP0R == 0x1248);
	}

	RTC_REG->ISR |= RTC_ISR_SHPF;
	CHECK(rtc_set_calibration(CLOCK, 0) == -EBUSY);
	RTC_REG->ISR &= ~RTC_ISR_SHPF;
	keep_calendar();

	RTC_REG->CR = RTC_CR_LPCKSEL | RTC_CR_BYPSHAD;
	CHECK(!rtc_set_calibration(CLOCK, 0));
	CHECK(RTC_REG->PSCLR == (128U << RTC_PSCLR_DIVA_INT_Pos | 256U));
	CHECK(rtc_set_calibration(CLOCK, INT32_MIN) == -EINVAL);
	CHECK(rtc_set_calibration(CLOCK, INT32_MAX) == -EINVAL);
	CHECK(rtc_set_calibration(CLOCK, -500000000) == -EINVAL);
	CHECK(!rtc_get_calibration(CLOCK, &ppb) && ppb == 0);
	RTC_REG->PSCLR = 0;
	CHECK(rtc_get_calibration(CLOCK, &ppb) == -EIO);
}
#endif

/* The oscillator sets both flags again and again, as if each took one of its periods */
static void acknowledge(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	RTC_REG->ISR |= RTC_ISR_INITF | RTC_ISR_RSF;
}

static K_TIMER_DEFINE(oscillator, acknowledge, NULL);

static const struct rtc_time leap_day = {
	.tm_year = 128,
	.tm_mon = 1,
	.tm_mday = 29,
	.tm_wday = 2,
	.tm_hour = 12,
};

/* Set the calendar while the flags come late, and leave the registers as after a reset */
static void set_late(void)
{
	RTC_REG->CR = 0;
	RTC_REG->ISR = RTC_ISR_INITS;
	CHECK(!rtc_set_time(CLOCK, &leap_day));
	k_timer_stop(&oscillator);
	CHECK(!(RTC_REG->ISR & RTC_ISR_INIT));
	CHECK(FIELD_GET(RTC_DR_DU_Msk, RTC_REG->DR) == 9);
	RTC_REG->ISR = 0;
	RTC_REG->DR = 0;
	RTC_REG->TR = 0;
}

/*
 * The first subsecond count after init comes a 256th of a second later at the nominal rate, 5.5 ms
 * at 7 kHz, the slowest LRC10 the watch accepts, and a few clock periods after that the flag.
 */
static void slow_flags(void)
{
	k_timer_start(&oscillator, K_MSEC(7), K_MSEC(7));
	set_late();
}

#ifdef CONFIG_SYSTEM_CLOCK_HW_CYCLES_PER_SEC_RUNTIME_UPDATE
static uint32_t full_rate;

static void speed_up(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	z_sys_clock_hw_cycles_per_sec_update(full_rate);
	k_timer_start(&oscillator, K_MSEC(3), K_MSEC(3));
}

static K_TIMER_DEFINE(governor, speed_up, NULL);

/*
 * An interrupt raises the CPU clock while the driver waits. A limit counted in the cycles of the
 * slow clock would be over in an eighth of its time.
 */
static void faster_clock(void)
{
	full_rate = sys_clock_hw_cycles_per_sec();
	z_sys_clock_hw_cycles_per_sec_update(full_rate / 8);
	k_timer_start(&governor, K_TICKS(1), K_NO_WAIT);
	set_late();
	CHECK(sys_clock_hw_cycles_per_sec() == full_rate);
}
#endif

int main(void)
{
	if (!device_is_ready(CLOCK))
		return 1;
	slow_flags();
#ifdef CONFIG_SYSTEM_CLOCK_HW_CYCLES_PER_SEC_RUNTIME_UPDATE
	faster_clock();
#endif
	calendar();
	shifted_time();
#ifdef CONFIG_RTC_CALIBRATION
	calibrate();
#endif
	printf("%d failure(s)\n", failures);
	exit(failures ? 1 : 0);
	return 0;
}
