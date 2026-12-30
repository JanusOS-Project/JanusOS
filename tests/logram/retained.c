// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What one program leaves for the next in the log RAM, over restarts of the machine: taken once,
 * out of the way of the log and of the crash record, and gone with a RAM that lost its header.
 */
#include "../../logram/logram_internal.h"
#include "../common/check.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/sys/reboot.h>

#include <stdlib.h>

LOG_MODULE_REGISTER(test);

int test_failures;

/* Past the log RAM, in RAM the machine keeps too: which start this is, and what failed before it */
static volatile struct {
	uint32_t magic;
	uint32_t start;
	uint32_t failures;
} *const kept = (void *)(DT_REG_ADDR(DT_NODELABEL(log_ram)) + DT_REG_SIZE(DT_NODELABEL(log_ram)));

#define KEPT_MAGIC 0x5445534B

static uint8_t left[LOGRAM_LEFT], got[LOGRAM_LEFT], zeros[LOGRAM_LEFT];

static _Noreturn void next_start(void)
{
	kept->failures = test_failures;
	kept->start++;
	sys_reboot(SYS_REBOOT_COLD);
	CODE_UNREACHABLE;
}

/* Nothing there: something is left, a log runs over the whole ring and a crash is recorded */
static void first(void)
{
	static uint8_t line[96], back[LOGRAM_SLOT - LOGRAM_LEFT];
	uint8_t *slot = logram_base + logram_bytes - LOGRAM_SLOT;
	uint64_t before = logram_seq();

	memset(got, 0xff, sizeof(got));
	CHECK(logram_take(got));
	CHECK(memcmp(got, zeros, sizeof(got)) == 0);

	/* Neither in the way of the record nor of the ring, to the last byte of both */
	memset(slot, 0xc3, sizeof(back));
	memset(back, 0xc3, sizeof(back));
	logram_leave(left);
	CHECK(memcmp(slot, back, sizeof(back)) == 0);
	CHECK(memcmp(slot + sizeof(back), left, sizeof(left)) == 0);
	memset(line, 'x', sizeof(line) - 1);
	while (logram_seq() - before < 2 * LOGRAM_RING_SIZE) {
		LOG_INF("%s", (const char *)line);
		log_flush();
	}
	CHECK(memcmp(slot, back, sizeof(back)) == 0);
	CHECK(memcmp(slot + sizeof(back), left, sizeof(left)) == 0);
	memset(slot, 0, sizeof(back));
}

/* It is there after the restart, once; the next program finds none */
static void second(void)
{
	CHECK_EQ(logram_session(), 2);
	CHECK(logram_take(got));
	CHECK(memcmp(got, left, sizeof(got)) == 0);
	CHECK(memcmp(LOGRAM_LAST, zeros, sizeof(zeros)) == 0);
	CHECK(logram_take(got));
	CHECK(memcmp(got, zeros, sizeof(got)) == 0);

	/* Left, and thought better of */
	logram_leave(left);
	logram_leave(NULL);
	CHECK(memcmp(LOGRAM_LAST, zeros, sizeof(zeros)) == 0);
	/* This one goes with the header */
	logram_leave(left);
	LOGRAM_HEAD->crc ^= 1;
}

static void third(void)
{
	CHECK_EQ(logram_session(), 1);
	CHECK(logram_take(got));
	CHECK(memcmp(got, zeros, sizeof(got)) == 0);
}

int main(void)
{
	for (size_t i = 0; i < sizeof(left); i++)
		left[i] = (uint8_t)(i * 5 + 1);
	if (kept->magic != KEPT_MAGIC) {
		kept->magic = KEPT_MAGIC;
		kept->start = 0;
		kept->failures = 0;
	}
	test_failures = (int)kept->failures;
	printf("start %u, session %u\n", (unsigned int)kept->start + 1,
	       (unsigned int)logram_session());
	switch (kept->start) {
	case 0:
		first();
		next_start();
	case 1:
		second();
		next_start();
	default:
		third();
		break;
	}
	printf("%d failure(s)\n", test_failures);
	exit(test_failures != 0);
}
