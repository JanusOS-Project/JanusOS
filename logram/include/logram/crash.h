/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The crash slot of the log RAM: the record of the last crash or hang.
 *
 * Kept with the log across the reset that follows (logram/logram.h), and said at the next
 * program's start, with the lines logged before it, once. A record is one of:
 *
 *   CRASH_FAULT  a fatal error, as Zephyr's k_sys_fatal_error_handler() has it: the reason,
 *                the registers it saved and the fault status registers on ARM, and the stack
 *   CRASH_HANG   a thread the watchdog's supervisor found late (osal/wdog.h): its name, and on
 *                ARM where it stopped and its stack
 *   CRASH_RESET  a reset by the watchdog, that no record of the supervisor's came before: the
 *                supervisor itself did not run
 *
 * The record names the session and the program it happened in, and where the ring stood then;
 * whether it has been said is a flag of its own.
 */
#ifndef LOGRAM_CRASH_H
#define LOGRAM_CRASH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The first word of a record, "JCR1". */
#define CRASH_MAGIC 0x3152434A /* "JCR1" */

/** What a record is of, struct crash_rec's kind: see the file's description. */
enum crash_kind {
	CRASH_FAULT = 1,
	CRASH_HANG = 2,
	CRASH_RESET = 3,
};

/** struct crash_rec's flags. */
#define CRASH_SAID 0x1u

/** The stack kept, from where the thread stopped, as much as fits in the slot. */
#define CRASH_STACK 3584

/** The record of a crash or hang, as the slot holds it. */
struct crash_rec {
	uint32_t magic;
	uint32_t session;
	uint32_t kind;
	/* A fault's K_ERR_* */
	uint32_t reason;
	uint32_t flags;
	char program[24];
	char thread[16];
	/* The ring's seq when it happened */
	uint64_t seq;
	/* r0, r1, r2, r3, r12, lr, pc, xpsr, as the CPU pushed them; 0 where not known */
	uint32_t regs[8];
	/* SCB's CFSR, HFSR, MMFAR and BFAR, of a fault on ARM */
	uint32_t fsr[4];
	uint32_t sp;
	uint32_t stack_len;
	uint8_t stack[CRASH_STACK];
	/* Of every byte above */
	uint32_t crc;
};

#ifdef CONFIG_JANUS_LOGRAM

/**
 * @brief The record in the slot, if one checks.
 *
 * @param rec Where it is copied.
 *
 * @return Whether *rec holds one.
 */
bool crash_get(struct crash_rec *rec);

/**
 * @brief The record in the slot, if one checks, where it is: read in place, as a record is too
 *        large for most stacks.
 *
 * @return The record, or NULL.
 */
const struct crash_rec *crash_peek(void);

/**
 * @brief Set flags of the record in the slot: CRASH_SAID.
 *
 * @param flags The flags to set, CRASH_SAID.
 */
void crash_set_flags(uint32_t flags);

/**
 * @brief A thread hung: recorded as CRASH_HANG. The watchdog's late hook (osal_wdog_on_late()).
 *
 * @param thread The thread, a k_tid_t.
 * @param name   Its name.
 */
void crash_hang(void *thread, const char *name);

#else

static inline bool crash_get(struct crash_rec *rec)
{
	(void)rec;
	return false;
}

static inline const struct crash_rec *crash_peek(void)
{
	return NULL;
}

static inline void crash_set_flags(uint32_t flags)
{
	(void)flags;
}

static inline void crash_hang(void *thread, const char *name)
{
	(void)thread;
	(void)name;
}

#endif /* CONFIG_JANUS_LOGRAM */

#ifdef __cplusplus
}
#endif

#endif /* LOGRAM_CRASH_H */
