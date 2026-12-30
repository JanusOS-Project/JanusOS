/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The power diary: what the watch did with its battery, and when
 * (docs/architecture/power-usage.md).
 *
 * With CONFIG_JANUS_USAGE whoever switches something that draws current says so here, and the
 * diary counts for how long, in the hour it happens in. It keeps times, counts and known causes,
 * never what they cost, which nothing here can measure. Without the option every call is empty.
 *
 * Counting never allocates, blocks, logs or wakes anything up. Unless a function says otherwise,
 * it may be called from any thread and from interrupts.
 */
#ifndef TRACE_USAGE_H
#define TRACE_USAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** What is in one state at a time. The diary counts the time spent in each state but 0. */
enum usage_state {
	/** The panel, lit: its brightness in percent, 1 to 100; 0 is dark. */
	USAGE_PANEL,
	/** The touch controller: 1 while it scans. */
	USAGE_TOUCH,
	/** The motion sensor: 1 while it streams samples, 0 while it waits for a movement. */
	USAGE_MOTION,
	/** The vibration motor: 1 while it turns. */
	USAGE_MOTOR,
	/** Bluetooth advertising: 1 slow, 2 fast. */
	USAGE_ADVERTISING,
	/** A Bluetooth connection: 1 at the idle parameters, 2 at the fast ones. */
	USAGE_CONNECTION,
	/** The supply: 1 on external power. */
	USAGE_SUPPLY,
	/** How many there are. */
	USAGE_STATES
};

/** What is counted in units. */
enum usage_unit {
	/** The graphics unit at work; microseconds. */
	USAGE_GPU_US,
	/** Frames written to the panel. */
	USAGE_FRAMES,
	/** Notifications sent over Bluetooth. */
	USAGE_SENT,
	/** Writes received over Bluetooth. */
	USAGE_RECEIVED,
	/** Flash pages read. */
	USAGE_FLASH_READ,
	/** Flash pages written. */
	USAGE_FLASH_WRITTEN,
	/** Flash blocks erased. */
	USAGE_FLASH_ERASED,
	/** Raises of the wrist the motion service told, whether or not the screen came on. */
	USAGE_RAISES,
	/** How many there are. */
	USAGE_UNITS
};

/** What ends a stretch of the lit panel. */
enum usage_end {
	/** None of the others: a restart, or not told. */
	USAGE_END_OTHER,
	/** Nobody touched the watch for as long as the display settings say. */
	USAGE_END_TIMEOUT,
	/** The wrist was lowered. */
	USAGE_END_LOWERED,
};

/** What ended a wait of the CPU. */
enum usage_by {
	/** Nothing told. */
	USAGE_BY_UNKNOWN,
	/** The kernel's next deadline was reached. */
	USAGE_BY_DEADLINE,
	/** The kernel's tick, at the next deadline or on the way to it. */
	USAGE_BY_TICK,
	/** The interrupt of a device that is known. */
	USAGE_BY_DEVICE,
	/** More than one of them at once. */
	USAGE_BY_SEVERAL,
};

#ifdef CONFIG_JANUS_USAGE
/**
 * @brief Say what state something is in from now on.
 *
 * The same state again changes nothing.
 *
 * @param what  Which.
 * @param level Its state, as #usage_state says; 0 is off.
 */
void usage_set(enum usage_state what, unsigned level);

/**
 * @brief Count units.
 *
 * @param what Which.
 * @param n    How many more.
 */
void usage_add(enum usage_unit what, uint32_t n);

/**
 * @brief Say what the user sees from now on, on the gui thread.
 *
 * What runs while the panel is lit counts for it as well as for the hour.
 *
 * @param name The destination's name in the catalog, or a system view's, such as "face" or
 *             "launcher"; copied, at most 23 bytes of it.
 */
void usage_front(const char *name);

/**
 * @brief Note an input the user made, so that a look at the watch can be told from its use.
 *
 * Each press of the finger, press of a button and turn of the crown that began, once.
 */
void usage_input(void);

/**
 * @brief Say why the panel is about to go dark, before #USAGE_PANEL becomes 0.
 *
 * @param why What ends it. Forgotten at the next input, which keeps the panel lit after all.
 */
void usage_ended(enum usage_end why);

/**
 * @brief Say which version runs, once, before the first hour ends.
 *
 * @param version Its whole version; copied, at most 23 bytes of it.
 */
void usage_build(const char *version);

/**
 * @brief Name the thread whose own wait ends first, as the CPU goes to wait in the dark.
 *
 * With interrupts locked. It counts for the wake if that is by the deadline and in time for it.
 *
 * @param thread Its name (osal_thread_waiting()), valid until the CPU has woken; NULL if no
 *               thread's wait is known to be the deadline.
 * @param us     How long from now its wait ends; 0 if that is known to be the deadline.
 */
void usage_deadline(const char *thread, uint64_t us);

/**
 * @brief Say what ended the wait that the recorder is told of next.
 *
 * With interrupts locked. A wait nothing is said of ended by #USAGE_BY_UNKNOWN.
 *
 * @param by     What did.
 * @param device For #USAGE_BY_DEVICE its name, a constant.
 */
void usage_woken(enum usage_by by, const char *device);

/**
 * @brief Tell the wall clock, from one thread, at the start of every minute and when it is set.
 *
 * This is what ends an hour. The diary has no timer of its own.
 *
 * @param utc        Seconds since 1970 as that minute began.
 * @param offset_min Local time minus UTC, in minutes.
 * @param began_ms   osal_time_ms() as that minute began.
 */
void usage_clock(uint32_t utc, int offset_min, uint32_t began_ms);

/**
 * @brief Close the hour under way early, as the watch is about to restart or to turn off.
 *
 * On the thread of usage_clock().
 */
void usage_close(void);

/** @name The records to store, for the service that keeps them (services/usage)
 *  One thread calls them all.
 *  @{ */

/** The largest record usage_export() gives, in bytes. */
#define USAGE_RECORD_MAX 256

/**
 * @brief Copy the next records that have not been stored, in the order they were made.
 *
 * Whole records only, each as usage_import() takes it. The same ones come again until
 * usage_stored() has been called.
 *
 * @param buf  Where to.
 * @param size Its size, at least #USAGE_RECORD_MAX.
 * @return How many bytes were written; 0 when there is nothing left to store.
 */
size_t usage_export(void *buf, size_t size);

/**
 * @brief Say that what the last usage_export() gave is stored.
 */
void usage_stored(void);

/**
 * @brief Say that the last usage_export() could not be stored, for the report's count.
 *
 * The records stay to be exported again.
 */
void usage_failed(void);

/**
 * @brief Take back stored records, the oldest first, before usage_restored().
 *
 * @param buf Bytes given by usage_export() in an earlier session, whole records.
 * @param len How many.
 * @return How many were taken in: less than @p len when the rest is not a record of this version.
 */
size_t usage_import(const void *buf, size_t len);

/**
 * @brief Say that every stored record is back, or that there is none to come.
 *
 * Until then no hour ends, and what happens is kept aside.
 */
void usage_restored(void);
/** @} */

/**
 * @brief Answer a read-only request, from thread context (docs/architecture/power-usage.md).
 *
 * @param line A command, "usage" and what follows it, NUL-terminated.
 * @param out  The answer, NUL-terminated.
 * @param size Its size, the NUL included.
 * @return Bytes without the NUL, or -EINVAL for no such command, -ERANGE for a sequence number
 *         that is gone or not there yet, -ENOSPC when not even one line fits.
 */
int usage_report(const char *line, char *out, size_t size);
#else
static inline void usage_set(enum usage_state what, unsigned level)
{
	(void)what;
	(void)level;
}
static inline void usage_add(enum usage_unit what, uint32_t n)
{
	(void)what;
	(void)n;
}
static inline void usage_front(const char *name)
{
	(void)name;
}
static inline void usage_input(void)
{
}
static inline void usage_ended(enum usage_end why)
{
	(void)why;
}
static inline void usage_build(const char *version)
{
	(void)version;
}
static inline void usage_deadline(const char *thread, uint64_t us)
{
	(void)thread;
	(void)us;
}
static inline void usage_woken(enum usage_by by, const char *device)
{
	(void)by;
	(void)device;
}
#endif
#endif
