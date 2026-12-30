// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Faults: an app thread writes kernel memory, and ends alone at the faulting store. Only where
 * domains are enforced: elsewhere nothing stops it.
 */
#include "harness.h"

#ifdef CONFIG_USERSPACE

#include "runtime/isolation/domain.h"
#include "runtime/isolation/fault.h"
#include "runtime/isolation/thread.h"

struct fault_block {
	uint32_t before;
	uint32_t after;
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

static struct fault_block s_fault_block;
/* Kernel memory an app thread writes to on its own; volatile keeps the stores in order */
static volatile uint32_t s_kernel_target = 0xA5A5A5A5;
static struct rtm_fault s_fault;
static int s_faults;

static void fault_handler(const struct rtm_fault *f)
{
	s_fault = *f;
	s_faults++;
}

/* Runs as an app thread: writes kernel memory */
static void user_bad_write(void *arg)
{
	volatile struct fault_block *b = arg;

	b->before = 1;
	s_kernel_target = 0;
	b->after = 1;
}

void test_fault(void)
{
	rtm_domain_t d;
	rtm_thread_t t;

	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;
	CHECK_EQ(rtm_domain_add(d, &s_fault_block, sizeof(s_fault_block), RTM_MEM_WRITE), RTM_OK);
	rtm_fault_set_handler(fault_handler);

	t = rtm_thread_create(d, "bad", user_bad_write, &s_fault_block, STACK_SIZE, HIGH_PRIO);
	CHECK(t != NULL);
	CHECK_EQ(s_fault_block.before, 1);
	/* It ends alone, and the system goes on */
	CHECK_EQ(s_faults, 1);
	CHECK(s_fault.thread == t);
	CHECK(s_fault.domain == d);
	CHECK_EQ(s_fault.kind, RTM_FAULT_MEMORY);
	CHECK_EQ(s_fault.addr, (uintptr_t)&s_kernel_target);
	CHECK(s_fault.pc != 0);
	CHECK(s_fault.contained);
	CHECK_EQ(s_fault_block.after, 0);
	CHECK_EQ(s_kernel_target, 0xA5A5A5A5);

	CHECK_EQ(rtm_domain_delete(d), RTM_OK);
	rtm_fault_set_handler(NULL);
}

#endif /* CONFIG_USERSPACE */
