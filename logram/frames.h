/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Validate the original exception frame before taking a retained snapshot.
 */
#ifndef JANUS_LOGRAM_FRAMES_H
#define JANUS_LOGRAM_FRAMES_H

#include <zephyr/kernel.h>

static inline size_t crash_stack_length(uintptr_t base, size_t size, uintptr_t sp, size_t capacity)
{
	if (!sp || sp < base || sp - base >= size || size > UINTPTR_MAX - base)
		return 0;
	return MIN(size - (sp - base), capacity);
}

#ifdef CONFIG_CPU_CORTEX_M
#include <cmsis_core.h>

static inline uintptr_t crash_thread_frame(const struct arch_esf *esf)
{
#ifdef CONFIG_EXTRA_EXCEPTION_INFO
	/* Zephyr copies the hardware frame to the handler stack. Only a
	 * saved PSP can point back into the interrupted thread's stack. */
	if (!(esf->extra_info.exc_return & EXC_RETURN_SPSEL) || !esf->extra_info.callee)
		return 0;
	return esf->extra_info.callee->psp;
#else
	return (uintptr_t)esf;
#endif
}

static inline void crash_fault_status(uint32_t *fsr, const struct arch_esf *esf)
{
#if defined(CONFIG_EXTRA_EXCEPTION_INFO) && defined(CONFIG_ARMV7_M_ARMV8_M_MAINLINE)
	/* The fault decoder may already have acknowledged the sticky bits. */
	if (esf != NULL) {
		fsr[0] = esf->extra_info.cfsr;
		fsr[1] = esf->extra_info.hfsr;
		fsr[2] = esf->extra_info.mmfar;
		fsr[3] = esf->extra_info.bfar;
		return;
	}
#else
	ARG_UNUSED(esf);
#endif
#ifdef CONFIG_ARMV7_M_ARMV8_M_MAINLINE
	fsr[0] = SCB->CFSR;
	fsr[1] = SCB->HFSR;
	fsr[2] = SCB->MMFAR;
	fsr[3] = SCB->BFAR;
#else
	ARG_UNUSED(fsr);
#endif
}
#endif

#endif /* JANUS_LOGRAM_FRAMES_H */
