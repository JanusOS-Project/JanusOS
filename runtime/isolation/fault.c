// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Faults. runtime decides, for osal's fatal error handler (osal/zephyr.h), whether a fault ends
 * the thread that made it alone, which is what a fault an app thread made in its own code wants.
 * Any other fault stops the system, or resets it with CONFIG_RESET_ON_FATAL_ERROR, as Zephyr's
 * own handler does.
 */
#include "internal.h"
#include "osal/zephyr.h"
#include "runtime/isolation/fault.h"

#include <zephyr/fatal.h>
#ifdef CONFIG_CPU_CORTEX_M
#include <cmsis_core.h>
#endif

static rtm_fault_handler_t s_fault_handler;

static bool contain(unsigned int reason, const void *esf);

void rtm_fault_set_handler(rtm_fault_handler_t handler)
{
	s_fault_handler = handler;
	osal_zephyr_on_fault(contain);
}

static enum rtm_fault_kind fault_kind(unsigned int reason)
{
	if (reason == K_ERR_STACK_CHK_FAIL)
		return RTM_FAULT_STACK;
#ifdef CONFIG_ARM
	if (reason == K_ERR_ARM_USAGE_STACK_OVERFLOW)
		return RTM_FAULT_STACK;
	if (reason >= K_ERR_ARM_MEM_GENERIC && reason <= K_ERR_ARM_BUS_FP_LAZY_STATE_PRESERVATION)
		return RTM_FAULT_MEMORY;
#endif
	return RTM_FAULT_OTHER;
}

/*
 * Whether the fault is t's alone: t is an app thread and faulted in its own code, not in a
 * handler of ours (it holds kernel locks there) nor in an interrupt that came while it ran.
 */
static bool fault_contained(struct rtm_thread *t, unsigned int reason, const struct arch_esf *esf)
{
#if defined(CONFIG_USERSPACE) && defined(CONFIG_CPU_CORTEX_M)
	bool unprivileged;

	if (t == NULL || t->calls > 0)
		return false;
	unprivileged = (t->thread.arch.mode & CONTROL_nPRIV_Msk) != 0;
	/* An overflow caught by the stack limit may leave no frame to look at */
	if (reason == K_ERR_STACK_CHK_FAIL)
		return unprivileged;
	if (esf == NULL || (esf->basic.xpsr & IPSR_ISR_Msk) != 0)
		return false;
	/* An oops comes from a Zephyr system call refusing the thread's arguments, privileged */
	return unprivileged || reason == K_ERR_KERNEL_OOPS;
#else
	ARG_UNUSED(t);
	ARG_UNUSED(reason);
	ARG_UNUSED(esf);
	return false;
#endif
}

static void fault_where(struct rtm_fault *f, const struct arch_esf *esf)
{
#ifdef CONFIG_CPU_CORTEX_M
	if (esf == NULL)
		return;
	f->pc = esf->basic.pc;
#ifdef CONFIG_EXTRA_EXCEPTION_INFO
	/* What the fault registers held when the fault came, before Zephyr cleared them */
	if (esf->extra_info.cfsr & SCB_CFSR_MMARVALID_Msk)
		f->addr = esf->extra_info.mmfar;
	else if (esf->extra_info.cfsr & SCB_CFSR_BFARVALID_Msk)
		f->addr = esf->extra_info.bfar;
#endif
#else
	ARG_UNUSED(f);
	ARG_UNUSED(esf);
#endif
}

/* Whether the fault ends its thread alone, told to the handler first; the thread ended if so */
static bool contain(unsigned int reason, const void *zesf)
{
	const struct arch_esf *esf = zesf;
	struct rtm_thread *t = rtm_thread_of(k_current_get());
	struct rtm_fault f = { 0 };
	rtm_fault_handler_t handler = s_fault_handler;

	f.thread = t;
	f.domain = t != NULL ? t->domain : NULL;
	f.kind = fault_kind(reason);
	fault_where(&f, esf);
	f.contained = fault_contained(t, reason, esf);
	if (f.kind != RTM_FAULT_MEMORY)
		f.addr = 0;

	if (handler != NULL)
		handler(&f);
	if (!f.contained)
		return false;
	rtm_thread_ended(t);
	return true;
}
