/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What logram.c and crash.c share: the RAM's layout (logram/logram.h).
 */
#ifndef LOGRAM_INTERNAL_H
#define LOGRAM_INTERNAL_H

#include "logram/crash.h"
#include "logram/logram.h"

#include <zephyr/sys/util.h>

#include <stdint.h>

#define LOGRAM_MAGIC 0x314C524A /* "JRL1" */
#define LOGRAM_SLOT  4096

BUILD_ASSERT(sizeof(struct crash_rec) <= LOGRAM_SLOT - LOGRAM_LEFT,
	     "the crash record fits its slot, and what one program leaves for the next after it");

struct logram_head {
	uint32_t magic;
	uint32_t size;
	uint32_t session;
	uint32_t pad;
	uint64_t seq;
	char program[24];
	/* Of the bytes above */
	uint32_t crc;
};

/* The RAM, NULL without it, and its bytes; the ring after the header, then the slot */
extern uint8_t *logram_base;
extern size_t logram_bytes;

#define LOGRAM_HEAD	 ((struct logram_head *)logram_base)
#define LOGRAM_RING	 (logram_base + sizeof(struct logram_head))
#define LOGRAM_RING_SIZE (logram_bytes - sizeof(struct logram_head) - LOGRAM_SLOT)
#define LOGRAM_SLOT_REC	 ((struct crash_rec *)(logram_base + logram_bytes - LOGRAM_SLOT))
#define LOGRAM_LAST	 (logram_base + logram_bytes - LOGRAM_LEFT)

/* The program's name, as logram_start() was given it, "" before */
extern const char *logram_program;

/* The session before this one, and what it was of, as the RAM said at the start */
extern uint32_t logram_prev_session;
extern char logram_prev_program[24];

/* The CRC a crash record carries, of its bytes before it (crash.c) */
uint32_t crash_crc(const struct crash_rec *r);

/* The slot's record said, with the lines before it, at the program's start (crash.c) */
void crash_say(void);

/* A reset by the watchdog with no record of it in the slot: recorded (crash.c) */
void crash_reset_by_watchdog(void);

#endif /* LOGRAM_INTERNAL_H */
