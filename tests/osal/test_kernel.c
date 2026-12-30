// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: the kernel, the time, interrupts and memory.
 */
#include "harness.h"

#include <string.h>

void test_kernel_and_time(void)
{
	uint32_t t0;

	CHECK(strncmp(osal_kernel_name(), "Zephyr ", 7) == 0);
	CHECK(!osal_in_isr());

	t0 = test_next_tick();
	osal_sleep_ms(100);
	CHECK_EQ(osal_time_ms() - t0, 100);

	/* Nothing else is ready, so yielding returns at once and time stands still */
	t0 = test_next_tick();
	osal_sleep_ms(0);
	CHECK_EQ(osal_time_ms() - t0, 0);
}

void test_irq_and_memory(void)
{
	osal_irq_state_t outer, inner;
	unsigned int named = 0;
	uint32_t t0;
	size_t used;
	uint8_t *p;

	outer = osal_irq_lock();
	inner = osal_irq_lock();
	osal_irq_unlock(inner);
	osal_irq_unlock(outer);
	/* Sleeping needs interrupts back on */
	t0 = test_next_tick();
	osal_sleep_ms(5);
	CHECK_EQ(osal_time_ms() - t0, 5);

	/* Any board has a line with a device, and no line that high */
	for (unsigned int i = 0; i < 240; i++) {
		const char *device = osal_irq_device(i);

		if (device != NULL) {
			CHECK(device[0] != '\0');
			named++;
		}
	}
	CHECK(named > 0);
	CHECK(osal_irq_device(100000) == NULL);

	used = osal_heap_used();
	p = osal_malloc(100);
	CHECK(p != NULL);
	if (p != NULL) {
		memset(p, 0x5A, 100);
		CHECK_EQ(p[99], 0x5A);
	}
	CHECK(osal_heap_used() >= used + 100);
	osal_free(p);
	CHECK_EQ(osal_heap_used(), used);
	osal_free(NULL);
	CHECK(osal_malloc((size_t)1 << 30) == NULL);
}
