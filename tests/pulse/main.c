// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The cases of the pulse module, and what one call of it takes of the processor and of the stack.
 */
#include "made.h"
#include "pulse_test.h"
#include "../common/check.h"

#include <zephyr/kernel.h>

#include <stdio.h>
#include <stdlib.h>

int test_failures;

/* QEMU counts an instruction as so many ns (CONFIG_QEMU_ICOUNT_SHIFT), whatever it is */
#define NS_PER_INSTRUCTION (1U << CONFIG_QEMU_ICOUNT_SHIFT)
/*
 * pulse_feed() may take 10 ms of a processor at 48 MHz, 480000 cycles. With so many instructions
 * it stays within them as long as one takes 1.5 cycles at most in the mean
 * (docs/development/pulse.md).
 */
#define INSTRUCTIONS_MAX 320000U
#define STACK_MAX	 512U

#define STACK_SIZE 2048U
static K_THREAD_STACK_DEFINE(stack, STACK_SIZE);
static struct k_thread thread;
static uint32_t most;

static void count(void *a, void *b, void *c)
{
	struct made m = made_rest(72);
	static struct pulse_second s;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	m.steps = 11000;
	m.shake = 600;
	m.stepping = 300;
	pulse_begin();
	for (unsigned i = 0; i < 30; i++) {
		uint32_t start;
		uint64_t ns;

		made_second(&m, &s);
		start = k_cycle_get_32();
		pulse_feed(&s);
		ns = k_cyc_to_ns_floor64(k_cycle_get_32() - start);
		most = MAX(most, (uint32_t)(ns / NS_PER_INSTRUCTION));
	}
}

static void test_work(void)
{
	const uint8_t *bottom = K_THREAD_STACK_BUFFER(stack);
	unsigned unused = 0;

	memset(K_THREAD_STACK_BUFFER(stack), 0xa5, STACK_SIZE);
	k_thread_create(&thread, stack, STACK_SIZE, count, NULL, NULL, NULL, K_PRIO_PREEMPT(1), 0,
			K_NO_WAIT);
	k_thread_join(&thread, K_FOREVER);
	while (unused < STACK_SIZE && bottom[unused] == 0xa5)
		unused++;
	/* Rounded, as an interrupt of the clock may be in it or not */
	printf("a call takes at most %u0000 instructions and %u00 bytes of stack\n",
	       (most + 9999) / 10000, (STACK_SIZE - unused + 99) / 100);
	CHECK(most <= INSTRUCTIONS_MAX);
	CHECK(STACK_SIZE - unused <= STACK_MAX);
}

int main(void)
{
	test_pulse();
	test_work();
	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}
