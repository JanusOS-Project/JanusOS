// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The program's log RAM and crash slot (logram) as dfu gives them to the web page,
 * for JBM's link and JanusOS's alike. A crash record goes out as LINK_LOG_CRASH_* lays
 * it out, little-endian: session (4), kind (4), reason (4), flags (4), program (24),
 * thread (16), the log's byte it happened at (8), r0 r1 r2 r3 r12 lr pc xpsr (4 each), CFSR
 * HFSR MMFAR BFAR (4 each), sp (4), the stack's bytes (4), and those bytes.
 */
#include "link/link.h"

#include "logram/crash.h"
#include "logram/logram.h"

#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <string.h>

/* The record's bytes ahead of the stack */
#define CRASH_HEAD 120

static size_t log_read(uint64_t seq, void *buf, size_t len, uint64_t *from, void *user)
{
	ARG_UNUSED(user);
	return logram_read(seq, buf, len, from);
}

static uint64_t log_end(uint32_t *session, void *user)
{
	ARG_UNUSED(user);
	*session = logram_session();
	return logram_seq();
}

static size_t log_crash(void *buf, size_t size, void *user)
{
	static struct crash_rec rec;
	uint8_t *p = buf;
	size_t stack;

	ARG_UNUSED(user);
	if (size < CRASH_HEAD || !crash_get(&rec))
		return 0;
	stack = MIN(MIN((size_t)rec.stack_len, sizeof(rec.stack)), size - CRASH_HEAD);
	sys_put_le32(rec.session, p);
	sys_put_le32(rec.kind, p + 4);
	sys_put_le32(rec.reason, p + 8);
	sys_put_le32(rec.flags, p + 12);
	memcpy(p + 16, rec.program, sizeof(rec.program));
	memcpy(p + 40, rec.thread, sizeof(rec.thread));
	sys_put_le64(rec.seq, p + 56);
	for (int i = 0; i < 8; i++)
		sys_put_le32(rec.regs[i], p + 64 + 4 * i);
	for (int i = 0; i < 4; i++)
		sys_put_le32(rec.fsr[i], p + 96 + 4 * i);
	sys_put_le32(rec.sp, p + 112);
	sys_put_le32((uint32_t)stack, p + 116);
	memcpy(p + CRASH_HEAD, rec.stack, stack);
	return CRASH_HEAD + stack;
}

static const struct dfu_log s_log = {
	.read = log_read,
	.end = log_end,
	.crash = log_crash,
};

const struct dfu_log *link_log(void)
{
	return logram_present() ? &s_log : NULL;
}
