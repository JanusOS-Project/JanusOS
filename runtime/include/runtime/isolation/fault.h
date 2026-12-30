/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Faults: what happens when a thread does what it may not.
 */
#ifndef RUNTIME_ISOLATION_FAULT_H
#define RUNTIME_ISOLATION_FAULT_H

#include "runtime/isolation/domain.h"
#include "runtime/isolation/thread.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What a faulting thread did. */
enum rtm_fault_kind {
	/** It touched memory it may not, or memory that is not there. */
	RTM_FAULT_MEMORY,
	/** It ran out of stack. */
	RTM_FAULT_STACK,
	/** Anything else, e.g. an undefined instruction, or a kernel call it may not make. */
	RTM_FAULT_OTHER,
};

/** A fault, as the handler set with rtm_fault_set_handler() sees it. */
struct rtm_fault {
	/** The thread that was running, or NULL if it is not an app thread. */
	rtm_thread_t thread;
	/** Its domain if it is an app thread, else NULL. */
	rtm_domain_t domain;
	/** What it did. */
	enum rtm_fault_kind kind;
	/** For #RTM_FAULT_MEMORY, the address it touched if the hardware recorded it, else 0. */
	uintptr_t addr;
	/** Where it was running, if known, else 0. */
	uintptr_t pc;
	/** true if only the thread ends; false if the system stops once the handler returns. */
	bool contained;
};

/**
 * @brief Told about a fault, see rtm_fault_set_handler().
 *
 * @param f The fault, valid only during the call.
 */
typedef void (*rtm_fault_handler_t)(const struct rtm_fault *f);

/**
 * @brief Set the function told about faults.
 *
 * A fault is a thread doing what the hardware or the kernel does not let it: touching memory it
 * may not, overflowing its stack, running an undefined instruction. An app thread that faults
 * in its own code ends alone, as if killed, and the system goes on. Any other fault, in a
 * kernel thread, an interrupt or a system call handler, stops the system.
 *
 * Either way @p handler is called first, in the fault's context with interrupts off. It must not
 * block, and may only make the calls allowed in interrupts: rtm_thread_kill(), for one, to end
 * the other threads of the faulting thread's domain.
 *
 * Where domains are not enforced, the hardware does not report an app thread's bad accesses,
 * and a fault usually stops the system without calling @p handler.
 *
 * @param handler The handler, or NULL for none.
 */
void rtm_fault_set_handler(rtm_fault_handler_t handler);

#ifdef __cplusplus
}
#endif

#endif /* RUNTIME_ISOLATION_FAULT_H */
