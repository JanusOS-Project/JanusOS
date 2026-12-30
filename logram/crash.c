// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The crash slot of the log RAM, see logram/crash.h: a fault recorded through osal's fatal
 * error handler (osal/zephyr.h), a hang through the watchdog's late hook (osal/wdog.h), a reset
 * of the watchdog's that neither recorded through the reset cause, and the record said at the
 * next start with the lines before it.
 */
#include "logram/crash.h"
#include "logram/logram.h"

#include "logram_internal.h"
#include "frames.h"

#include "osal/osal.h"
#include "osal/zephyr.h"

#include <zephyr/drivers/hwinfo.h>
#include <zephyr/fatal.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/crc.h>

#ifdef CONFIG_CPU_CORTEX_M
#include <cmsis_core.h>
#endif

#include <string.h>

LOG_MODULE_DECLARE(logram, CONFIG_JANUS_LOGRAM_LOG_LEVEL);

uint32_t crash_crc(const struct crash_rec *r)
{
	return crc32_ieee((const uint8_t *)r, offsetof(struct crash_rec, crc));
}

bool crash_get(struct crash_rec *rec)
{
	if (!logram_present())
		return false;
	memcpy(rec, LOGRAM_SLOT_REC, sizeof(*rec));
	return rec->magic == CRASH_MAGIC && rec->crc == crash_crc(rec) &&
	       rec->stack_len <= CRASH_STACK;
}

const struct crash_rec *crash_peek(void)
{
	const struct crash_rec *r = LOGRAM_SLOT_REC;

	if (!logram_present())
		return NULL;
	return r->magic == CRASH_MAGIC && r->crc == crash_crc(r) && r->stack_len <= CRASH_STACK ?
		       r :
		       NULL;
}

void crash_set_flags(uint32_t flags)
{
	struct crash_rec *r = LOGRAM_SLOT_REC;

	if (crash_peek() == NULL)
		return;
	r->flags |= flags;
	r->crc = crash_crc(r);
}

/* The thread's stack from sp up, as much as fits and the stack holds */
static void __maybe_unused keep_stack(struct crash_rec *r, const struct k_thread *t, uintptr_t sp)
{
#ifdef CONFIG_THREAD_STACK_INFO
	size_t len =
		crash_stack_length(t->stack_info.start, t->stack_info.size, sp, sizeof(r->stack));

	if (!len)
		return;
	r->sp = (uint32_t)sp;
	r->stack_len = (uint32_t)len;
	memcpy(r->stack, (const void *)sp, r->stack_len);
#else
	ARG_UNUSED(r);
	ARG_UNUSED(t);
	ARG_UNUSED(sp);
#endif
}

/* A new record of kind, of the session running and the thread t, without the CRC yet */
static struct crash_rec *begin(enum crash_kind kind, const struct k_thread *t)
{
	struct crash_rec *r = LOGRAM_SLOT_REC;
	const char *name = t != NULL ? k_thread_name_get((k_tid_t)t) : NULL;

	memset(r, 0, sizeof(*r));
	r->magic = CRASH_MAGIC;
	r->session = logram_session();
	r->kind = kind;
	r->seq = logram_seq();
	strncpy(r->program, logram_program, sizeof(r->program) - 1);
	strncpy(r->thread, name != NULL && name[0] ? name : "?", sizeof(r->thread) - 1);
	return r;
}

/* Called from osal's fatal error handler, with interrupts locked, before the system stops */
static void record_fault(unsigned int reason, const void *zesf)
{
	const struct arch_esf *esf = zesf;
	struct crash_rec *r;

	if (!logram_present())
		return;
	r = begin(CRASH_FAULT, k_current_get());
	r->reason = reason;
#ifdef CONFIG_CPU_CORTEX_M
	if (esf != NULL) {
		memcpy(r->regs, &esf->basic, sizeof(r->regs));
		keep_stack(r, k_current_get(), crash_thread_frame(esf));
	}
	crash_fault_status(r->fsr, esf);
#else
	ARG_UNUSED(esf);
#endif
	r->crc = crash_crc(r);
}

void crash_hang(void *thread, const char *name)
{
	const struct k_thread *t = thread;
	struct crash_rec *r;

	ARG_UNUSED(name);
	if (!logram_present())
		return;
	r = begin(CRASH_HANG, t);
#if defined(CONFIG_CPU_CORTEX_M)
	/*
	 * A thread switched out has the frame the CPU pushed, where it stopped, at the top of its
	 * stack, past the registers PendSV saved itself
	 */
	{
		uintptr_t psp = t->callee_saved.psp;

		keep_stack(r, t, psp);
		if (r->stack_len >= sizeof(r->regs))
			memcpy(r->regs, r->stack, sizeof(r->regs));
	}
#endif
	r->crc = crash_crc(r);
}

void crash_reset_by_watchdog(void)
{
#ifdef CONFIG_HWINFO
	const struct crash_rec *had;
	struct crash_rec *r;
	uint32_t cause;

	if (hwinfo_get_reset_cause(&cause) != 0)
		return;
	/* The first program after the reset is the one to read it: cleared for the next */
	(void)hwinfo_clear_reset_cause();
	if (!(cause & RESET_WATCHDOG) || logram_prev_session == 0)
		return;
	had = crash_peek();
	if (had != NULL && had->session == logram_prev_session)
		return;
	r = begin(CRASH_RESET, NULL);
	r->session = logram_prev_session;
	memcpy(r->program, logram_prev_program,
	       strnlen(logram_prev_program, sizeof(r->program) - 1));
	r->crc = crash_crc(r);
#endif
}

static const char *kind_name(uint32_t kind)
{
	switch (kind) {
	case CRASH_FAULT:
		return "fault";
	case CRASH_HANG:
		return "hang";
	case CRASH_RESET:
		return "reset by the watchdog";
	default:
		return "?";
	}
}

/*
 * The last lines the ring holds before seq, n of them at most, said one a line: the ring is
 * read back from a little before, and the lines cut where they end
 */
static void say_lines_before(uint64_t seq, unsigned int n)
{
	static char buf[2048];
	uint64_t from = seq > sizeof(buf) - 1 ? seq - (sizeof(buf) - 1) : 0;
	size_t len = logram_read(from, buf, MIN((uint64_t)sizeof(buf) - 1, seq - from), &from);
	char *p, *start;
	unsigned int found = 0;

	buf[len] = '\0';
	/* Back from the end, the start of the nth line before it */
	start = buf;
	for (p = buf + len; p > buf; p--) {
		if (p[-1] == '\n' && p != buf + len && ++found == n) {
			start = p;
			break;
		}
	}
	/* A line the read began in the middle of is left out */
	if (start == buf && from > 0) {
		p = strchr(buf, '\n');
		start = p != NULL ? p + 1 : buf + len;
	}
	while (*start != '\0') {
		char *end = strchr(start, '\n');

		if (end != NULL)
			*end = '\0';
		LOG_WRN("| %s", start);
		if (end == NULL)
			break;
		start = end + 1;
	}
}

void crash_say(void)
{
	const struct crash_rec *rec = crash_peek();

	if (rec == NULL || (rec->flags & CRASH_SAID))
		return;
	LOG_WRN("session %u (%s): %s in %s, reason %u, pc 0x%08x lr 0x%08x, sp 0x%08x",
		(unsigned int)rec->session, rec->program[0] ? rec->program : "?",
		kind_name(rec->kind), rec->thread, (unsigned int)rec->reason,
		(unsigned int)rec->regs[6], (unsigned int)rec->regs[5], (unsigned int)rec->sp);
	if (rec->kind == CRASH_FAULT && (rec->fsr[0] | rec->fsr[1]))
		LOG_WRN("cfsr 0x%08x hfsr 0x%08x mmfar 0x%08x bfar 0x%08x",
			(unsigned int)rec->fsr[0], (unsigned int)rec->fsr[1],
			(unsigned int)rec->fsr[2], (unsigned int)rec->fsr[3]);
	if (CONFIG_JANUS_LOGRAM_LINES_SAID > 0) {
		LOG_WRN("the last lines before it:");
		say_lines_before(rec->seq, CONFIG_JANUS_LOGRAM_LINES_SAID);
	}
	crash_set_flags(CRASH_SAID);
}

static int crash_init(void)
{
	osal_zephyr_on_fatal(record_fault);
	osal_wdog_on_late(crash_hang);
	return 0;
}

SYS_INIT(crash_init, PRE_KERNEL_1, 1);
