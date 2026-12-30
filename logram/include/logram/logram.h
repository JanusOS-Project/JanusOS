/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The log RAM: the lines JBM and JanusOS log, kept across a reset.
 *
 * The retained log_ram region holds a ring of every line logged, as the
 * console has it, after a header, and in its last 4 KB a slot for the record of the last crash
 * or hang:
 *
 *   header  magic, the ring's size, the session, the bytes ever written into the ring (seq),
 *           the program the session is of, and a CRC of all of it
 *   ring    byte seq of the log at seq % size: the last size bytes of it, oldest first
 *   slot    the last crash or hang (logram/crash.h), and in its last LOGRAM_LEFT bytes what one
 *           program leaves for the next, a secret among it (logram_leave())
 *
 * Every program that starts takes the next session as Zephyr starts, its lines appended to the
 * last session's, JBM's, JanusOS's and JBM's again one log; a header that
 * does not check, as after a power-on, starts the ring anew at session 1. Lines go in as they
 * are logged (LOG_MODE_IMMEDIATE), so a reset loses none.
 *
 * Without the chosen node, as on mps2, there is no log RAM: nothing is kept, and the calls do
 * nothing.
 */
#ifndef LOGRAM_LOGRAM_H
#define LOGRAM_LOGRAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Bytes a program can leave for the next one */
#define LOGRAM_LEFT 48

#ifdef CONFIG_JANUS_LOGRAM

/**
 * @brief The program's own start, in main(), first thing: its session's first line, then what
 * the slot holds that has not been said, with the lines before it.
 *
 * The first program to start after a reset of the watchdog's, which a hang that let no thread
 * of the supervisor's run left no record of, records it as a hang of the session before
 * (logram/crash.h); the reset cause is cleared then.
 *
 * @param program The program's name and version, as the line says it.
 */
void logram_start(const char *program);

/**
 * @brief Whether there is a log RAM.
 *
 * @return true if the devicetree has one.
 */
bool logram_present(void);

/**
 * @brief The session running now, 0 without a log RAM.
 *
 * @return The session.
 */
uint32_t logram_session(void);

/**
 * @brief The bytes ever written into the ring, the next one's seq; 0 without a log RAM.
 *
 * @return The next byte's seq.
 */
uint64_t logram_seq(void);

/**
 * @brief Read the ring's bytes from seq on.
 *
 * @param seq A byte's seq; one the ring no longer holds, written over, reads from the oldest.
 * @param buf Where to.
 * @param len Its size.
 * @param from The seq of the first byte read.
 *
 * @return The bytes read, 0 at the end.
 */
size_t logram_read(uint64_t seq, void *buf, size_t len, uint64_t *from);

/**
 * @brief Leave something for the next program, right before a restart. It is not in the log, and
 * no reader of the log or of the crash record gets it. One thread at a time, as logram_take().
 *
 * @param left The bytes, which are to check themselves: the RAM may lose them. NULL to wipe what
 *             is there.
 */
void logram_leave(const uint8_t left[LOGRAM_LEFT]);

/**
 * @brief Take what the last program that left something left, and wipe it.
 *
 * @param left Where it goes: whatever the RAM had, zeros if nothing was left.
 *
 * @return false, and only zeros, without a log RAM.
 */
bool logram_take(uint8_t left[LOGRAM_LEFT]);

#else

static inline void logram_start(const char *program)
{
	(void)program;
}

static inline bool logram_present(void)
{
	return false;
}

static inline uint32_t logram_session(void)
{
	return 0;
}

static inline uint64_t logram_seq(void)
{
	return 0;
}

static inline size_t logram_read(uint64_t seq, void *buf, size_t len, uint64_t *from)
{
	(void)seq;
	(void)buf;
	(void)len;
	*from = 0;
	return 0;
}

static inline void logram_leave(const uint8_t left[LOGRAM_LEFT])
{
	(void)left;
}

static inline bool logram_take(uint8_t left[LOGRAM_LEFT])
{
	for (size_t i = 0; i < LOGRAM_LEFT; i++)
		left[i] = 0;
	return false;
}

#endif /* CONFIG_JANUS_LOGRAM */

#ifdef __cplusplus
}
#endif

#endif /* LOGRAM_LOGRAM_H */
