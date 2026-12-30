// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Halt test: a fault an app thread makes in its own code, in user mode, ends that thread alone
 * and the system goes on; one it makes in kernel mode stops the system. The kernel-mode fault
 * comes from a Zephyr system call of the test's own, not through runtime's entry, so the thread
 * is not in a system call of runtime's either way: only its mode tells the two apart.
 *
 * Built once for each case (CONFIG_JANUS_TEST_HALT_IN_KERNEL). twister reads what it prints, the
 * fault handler included: whether runtime takes the fault for the app's alone.
 */
#include "halt_call.h"

#include "runtime/isolation/domain.h"
#include "runtime/isolation/fault.h"
#include "runtime/isolation/thread.h"

#include "osal/osal.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <stdio.h>
#include <stdlib.h>

#define RUNNER_PRIO 10
#define APP_PRIO    20
#define STACK_SIZE  4096
#define SECRET	    0x5ec2e7u

BUILD_ASSERT(IS_ENABLED(CONFIG_USERSPACE), "app threads must run in user mode");

/* Kernel memory: an app thread that writes it faults in user mode */
static uint32_t s_secret = SECRET;

void z_impl_halt_fault(void)
{
	__builtin_trap();
}

static inline void z_vrfy_halt_fault(void)
{
	z_impl_halt_fault();
}
/* The generated entry is not static and has no prototype of its own */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-prototypes"
#include <zephyr/syscalls/halt_fault_mrsh.c>
#pragma GCC diagnostic pop

static void app_entry(void *arg)
{
	ARG_UNUSED(arg);
	if (IS_ENABLED(CONFIG_JANUS_TEST_HALT_IN_KERNEL))
		halt_fault();
	else
		s_secret = 0;
}

/* In the fault's context, with interrupts off: printk, not printf */
static void on_fault(const struct rtm_fault *f)
{
	printk("halt: the fault is %sthe app's alone\n", f->contained ? "" : "not ");
}

static void runner(void *arg)
{
	rtm_domain_t d = rtm_domain_create();

	ARG_UNUSED(arg);
	rtm_fault_set_handler(on_fault);
	if (d == NULL || rtm_thread_init() != RTM_OK) {
		printf("halt: cannot start\n");
		exit(1);
	}
	printf("halt: an app thread faults in %s mode\n",
	       IS_ENABLED(CONFIG_JANUS_TEST_HALT_IN_KERNEL) ? "kernel" : "user");
	if (rtm_thread_create(d, "app", app_entry, NULL, STACK_SIZE, APP_PRIO) == NULL) {
		printf("halt: cannot make the app thread\n");
		exit(1);
	}
	/* The app thread runs, below the runner, and faults */
	osal_sleep_ms(10);

	/* Only the user-mode fault gets here: the thread has ended, its domain can go */
	if (s_secret != SECRET || rtm_domain_delete(d) != RTM_OK) {
		printf("halt: the app thread did not end alone\n");
		exit(1);
	}
	printf("halt: the system goes on\n");
	exit(0);
}

int main(void)
{
	osal_kernel_init();
	if (osal_thread_create("runner", runner, NULL, STACK_SIZE, RUNNER_PRIO) == NULL) {
		printf("halt: cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
