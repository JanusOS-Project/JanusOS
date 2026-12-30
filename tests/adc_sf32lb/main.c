// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Start the SF32LB ADC's reference through runtime PM, and read a channel after it.
 */
#include <zephyr/device.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/device_runtime.h>
#include <register.h>
#include <stdlib.h>
#include <stdio.h>

#include "../common/check.h"

#define ADC	DEVICE_DT_GET(DT_NODELABEL(adc_chip))
#define REGS	((GPADC_TypeDef *)DT_REG_ADDR(DT_NODELABEL(adc_chip)))
#define CHANNEL 3
/* The driver's own, dropped as the reference returns */
#define DROPPED 4

int test_failures;

static int clock_on(const struct device *dev, clock_control_subsys_t clock)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(clock);
	return 0;
}

static DEVICE_API(clock_control, clock_api) = { .on = clock_on };
DEVICE_DT_DEFINE(DT_NODELABEL(adc_clock), NULL, NULL, NULL, NULL, PRE_KERNEL_1, 0, &clock_api);

static atomic_t conversions;
/* Conversions that a thread below the user's has seen go by */
static atomic_t seen;

/* The converter: at each tick it takes the acknowledgement, then a start, and is done with it */
static void convert(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	if (REGS->GPADC_IRQ & GPADC_GPADC_IRQ_GPADC_ICR)
		REGS->GPADC_IRQ &= ~(GPADC_GPADC_IRQ_GPADC_ICR | GPADC_GPADC_IRQ_GPADC_IRSR);
	if (!(REGS->ADC_CTRL_REG & GPADC_ADC_CTRL_REG_ADC_START))
		return;
	REGS->ADC_CTRL_REG &= ~GPADC_ADC_CTRL_REG_ADC_START;
	REGS->ADC_RDATA1 = 1234U << GPADC_ADC_RDATA0_SLOT1_RDATA_Pos;
	REGS->GPADC_IRQ |= GPADC_GPADC_IRQ_GPADC_IRSR;
	atomic_inc(&conversions);
	if (!(REGS->GPADC_IRQ & GPADC_GPADC_IRQ_GPADC_IMR))
		NVIC_SetPendingIRQ(DT_IRQN(DT_NODELABEL(adc_chip)));
}

static K_TIMER_DEFINE(converter, convert, NULL);

static void watch(void *a, void *b, void *c)
{
	atomic_val_t last = 0;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		atomic_val_t now = atomic_get(&conversions);

		if (now != last)
			atomic_inc(&seen);
		last = now;
		k_busy_wait(50);
	}
}

static K_THREAD_STACK_DEFINE(stack, 1024);
static struct k_thread watcher;

/* Take the device for its first user and give it back. How many ms it took to start. */
static int64_t start_reference(void)
{
	int64_t before;
	int64_t took;

	atomic_clear(&conversions);
	atomic_clear(&seen);
	before = k_uptime_get();
	CHECK(pm_device_runtime_get(ADC) == 0);
	took = k_uptime_get() - before;
	CHECK(REGS->ADC_CFG_REG1 & GPADC_ADC_CFG_REG1_ANAU_GPADC_LDOREF_EN);
	CHECK(REGS->ADC_SLOT0_REG == 0);
	CHECK(REGS->ADC_SLOT3_REG & GPADC_ADC_SLOT0_REG_SLOT_EN);
	CHECK(pm_device_runtime_put(ADC) == 0);
	CHECK(!(REGS->ADC_CFG_REG1 & GPADC_ADC_CFG_REG1_ANAU_GPADC_LDOREF_EN));
	return took;
}

int main(void)
{
	const struct adc_channel_cfg channel = {
		.gain = ADC_GAIN_1,
		.reference = ADC_REF_INTERNAL,
		.acquisition_time = ADC_ACQ_TIME_DEFAULT,
		.channel_id = CHANNEL,
		.input_positive = CHANNEL,
	};
	uint16_t value = 0;
	const struct adc_sequence sequence = {
		.channels = BIT(CHANNEL),
		.buffer = &value,
		.buffer_size = sizeof(value),
		.resolution = 12,
	};

	if (!device_is_ready(ADC))
		return 1;
	k_timer_start(&converter, K_TICKS(1), K_TICKS(1));
	k_thread_create(&watcher, stack, K_THREAD_STACK_SIZEOF(stack), watch, NULL, NULL, NULL,
			K_LOWEST_APPLICATION_THREAD_PRIO, 0, K_NO_WAIT);
	CHECK(adc_channel_setup(ADC, &channel) == 0);

	/* Threads below the user's run between the conversions */
	start_reference();
	CHECK_EQ(atomic_get(&conversions), DROPPED);
	CHECK(atomic_get(&seen) >= DROPPED - 1);

	/* The reference started, a read has its own conversion */
	atomic_clear(&conversions);
	CHECK(adc_read(ADC, &sequence) == 0);
	CHECK_EQ(value, 1234);
	CHECK_EQ(atomic_get(&conversions), DROPPED + 1);

	/* Conversions that do not end hold the user up for a bounded time */
	k_timer_stop(&converter);
	CHECK(start_reference() < 100);
	printf("%d failure(s)\n", test_failures);
	exit(test_failures ? 1 : 0);
	return 0;
}
