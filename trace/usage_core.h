/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the diary's parts share: the counters of the hour under way, the rings of what is
 * finished, and the calls the power recorder feeds it with (docs/architecture/power-usage.md).
 */

#ifndef JANUS_TRACE_USAGE_CORE_H
#define JANUS_TRACE_USAGE_CORE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef CONFIG_JANUS_USAGE
#include "trace/usage.h"

/* CPU rates told apart. Any later one counts as the last. */
#define USAGE_RATES 4
/* A name with its NUL */
#define USAGE_NAME_SIZE 24
/* The id both kinds of names share once the table is full */
#define USAGE_OTHER CONFIG_JANUS_USAGE_NAMES
#define USAGE_IDS   (CONFIG_JANUS_USAGE_NAMES + 1)
/* Events kept aside until the earlier sessions are back and the clock is known */
#define USAGE_ASIDE 32
/* Threads followed at a time */
#define USAGE_TASKS 48

/* Bits of an hour's flags */
enum usage_flag {
	/* Starts after its hour did */
	USAGE_LATE = 1,
	/* Ends before its hour does */
	USAGE_EARLY = 2,
	/* The clock was not known */
	USAGE_UNSET = 4,
	/* Under way */
	USAGE_OPEN = 8,
};

/* Why the CPU waited lightly in the dark */
enum usage_shallow {
	SHALLOW_TIMER,
	SHALLOW_RADIO,
	SHALLOW_DEVICE,
	SHALLOW_COST,
	SHALLOW_OTHER,
	USAGE_SHALLOW
};

/* The numbers of an hour, in the report's order. A change needs a new format version. */
enum usage_col {
	COL_SPAN_MS,
	COL_MV0,
	COL_MV1,
	COL_PCT0,
	COL_PCT1,
	COL_SUPPLY_MS,
	COL_LIT_MS,
	COL_LIGHT,
	COL_FRAMES,
	COL_RUN_MS,
	COL_IDLE_MS = COL_RUN_MS + USAGE_RATES,
	COL_DEEP_MS,
	COL_DEEP_N,
	COL_GPU_US,
	COL_TOUCH_MS,
	COL_MOTION_MS,
	COL_MOTOR_MS,
	COL_ADV_SLOW_MS,
	COL_ADV_FAST_MS,
	COL_CONN_IDLE_MS,
	COL_CONN_FAST_MS,
	COL_SENT,
	COL_RECEIVED,
	COL_FLASH_READ,
	COL_FLASH_WRITTEN,
	COL_FLASH_ERASED,
	COL_WAKE_CROWN,
	COL_WAKE_LOWER,
	COL_WAKE_TOUCH,
	COL_WAKE_WRIST,
	COL_WAKE_OTHER,
	COL_RAISES,
	COL_UNUSED,
	COL_UNUSED_MS,
	/* The deep sleep in the dark alone */
	COL_DARK_DEEP_MS,
	/* Light waits in the dark, in the order of enum usage_shallow */
	COL_WAIT_MS,
	COL_BUILD = COL_WAIT_MS + USAGE_SHALLOW,
	USAGE_COLS
};

/* One hour, or a part of one, as it is reported and stored */
struct usage_hour {
	uint32_t utc;
	int16_t offset_min;
	uint16_t flags;
	uint32_t v[USAGE_COLS];
};

/* A destination in one hour */
struct usage_app {
	uint32_t lit_ms, light, run_ms, kcycles, gpu_us, frames, tail_ms;
	uint16_t visits, inputs;
	uint8_t id;
};

/* A thread in one hour */
struct usage_thread {
	uint32_t kcycles, dark_kcycles;
	uint8_t id;
};

/* What woke the CPU in the dark in one hour, and from what */
struct usage_waker {
	uint16_t deep, idle;
	uint8_t id;
	/* Of its name, for the store */
	uint8_t kind;
};

/* A finished hour and where its rows are: counted from the first row ever, as events are */
struct usage_slot {
	struct usage_hour hour;
	uint32_t apps, threads, wakers;
	/* The events written before the hour ended */
	uint32_t events;
	uint8_t app_count, thread_count, waker_count;
};

enum usage_event_kind {
	EVENT_START,
	EVENT_LIT,
	EVENT_FRONT,
	EVENT_SUPPLY,
	EVENT_CLOCK,
	USAGE_EVENT_KINDS
};

/* A stretch the panel was lit, as the detail of its event */
#define LIT_DETAIL(source, end, inputs) ((source) | (end) << 4 | (inputs) << 8)
#define LIT_SOURCE(detail)		((detail) & 0xF)
#define LIT_END(detail)			((detail) >> 4 & 0xF)
#define LIT_INPUTS(detail)		((detail) >> 8)
#define LIT_INPUTS_MAX			0xFFFFF

struct usage_event {
	/* When it began */
	uint32_t utc;
	uint32_t ms;
	uint32_t kind : 4;
	uint32_t detail : 28;
	int32_t extra;
};

/* An event without a UTC time yet */
struct usage_early_event {
	uint64_t at;
	struct usage_event event;
};

enum usage_name_kind {
	USAGE_APP,
	USAGE_THREAD,
	/* What woke the CPU: a thread's own timed wait, a device's interrupt, or neither known */
	USAGE_WAIT,
	USAGE_IRQ,
	USAGE_WAKE,
	/* A version of JanusOS */
	USAGE_BUILD,
	USAGE_NAME_KINDS
};

struct usage_name {
	/* Empty while the entry is free; written once */
	char text[USAGE_NAME_SIZE];
	uint8_t kind;
};

/* What a destination used in the hour under way */
struct usage_tally {
	/* Percent times ms, us and thousandths of a cycle */
	uint64_t light, run_us, mcycles, gpu_us;
	uint32_t lit_ms, frames, tail_ms;
	uint16_t visits, inputs;
};

/* The hour under way. Its columns hold what is counted as it is reported; the rest is here. */
struct usage_part {
	struct usage_hour hour;
	/* Uptime in ms, and the hour of the clock it lies in */
	uint64_t began;
	uint32_t number;
	uint64_t light, run_us[USAGE_RATES], idle_us, deep_us, gpu_us;
	uint64_t shallow_us[USAGE_SHALLOW];
	uint64_t dark_deep_us;
	struct usage_tally apps[USAGE_IDS];
	/* Of a thread: with the panel lit, and dark */
	uint64_t cycles[USAGE_IDS][2];
	/* Of a waker: from a light wait, and from deep sleep */
	uint16_t wakes[USAGE_IDS][2];
};

/* A thread as the last walk saw it */
struct usage_task {
	const void *thread;
	uint64_t cycles;
	uint32_t walk;
	uint8_t id;
};

/* What of the rings has been stored: the next event, hour, table of its rows and row */
struct usage_cursor {
	uint32_t event, hour;
	uint8_t stage, row;
};

/* All of it under osal_irq_lock(). Zeroed it is the state before boot. */
struct usage_core {
	/* Uptime in ms without the wrap; up to when the open part has been counted */
	uint64_t now, settled;
	/* Slept since boot, and awake time already counted */
	uint64_t asleep_us, awake_us;
	uint8_t level[USAGE_STATES];
	/* The states, then the units, that were ever told */
	uint32_t sources;
	uint32_t hz[USAGE_RATES];
	uint8_t rate;
	uint16_t mv;
	uint8_t pct;

	/* What is in front, once told, and the stretch the panel is lit */
	bool fronted;
	uint8_t front;
	uint8_t key, source, end;
	uint32_t inputs;
	uint64_t lit_since, front_since, last_input;

	/* The wait under way or just over: why it is a light one, and what ended it */
	uint8_t shallow, cause;
	const char *device;
	/* The thread whose own wait ends first, and in how many us from the start of the wait */
	const char *waiting;
	uint64_t waiting_us;
	uint8_t build;
	bool built;

	/* UTC in ms at uptime 0 */
	int64_t base_ms;
	int16_t offset_min;
	bool clocked, restored;
	uint32_t session;

	struct usage_part part[2];
	uint8_t open;
	/* The other part is on its way into the rings */
	bool closing;

	struct usage_task tasks[USAGE_TASKS];
	uint32_t walk;
	/* The idle thread's name, once a walk met it */
	bool idle_known;
	uint8_t idle_id;

	struct usage_name names[CONFIG_JANUS_USAGE_NAMES];
	bool overflow[USAGE_NAME_KINDS];
	/* Where the names of the last wakes are, by the address of their text */
	struct {
		const char *text;
		uint8_t kind, id;
	} seen[8];

	struct usage_early_event aside[USAGE_ASIDE];
	uint8_t aside_count;

	/* The rings; each _end counts all that was ever written */
	uint32_t hour_end, app_end, thread_end, waker_end, event_end;
	struct usage_slot hours[CONFIG_JANUS_USAGE_HOURS];
	struct usage_app apps[CONFIG_JANUS_USAGE_ROWS];
	struct usage_thread threads[CONFIG_JANUS_USAGE_ROWS];
	struct usage_waker wakers[CONFIG_JANUS_USAGE_ROWS];
	struct usage_event events[CONFIG_JANUS_USAGE_EVENTS];

	struct usage_cursor stored, exported;
	uint32_t errors;
};

extern struct usage_core usage;

/* The first of a ring still there */
static inline uint32_t usage_first(uint32_t end, uint32_t size)
{
	return end > size ? end - size : 0;
}

/*
 * The recorder's hooks (trace/power.c). usage_idle() runs on every wake of the CPU, with
 * interrupts locked.
 */
void usage_begin(uint32_t session, uint32_t reset);
void usage_idle(bool deep, uint64_t us);
/* Before a wait in the dark: the idle policy's enum pmon_reason */
void usage_choice(unsigned reason);
void usage_rate(uint32_t hz);
void usage_wake(unsigned key);
void usage_battery(uint16_t mv, uint8_t pct);

/*
 * With interrupts locked.
 */

/* Count the open part up to now; the uptime in ms */
uint64_t usage_settle(void);
/* UTC at an uptime, 0 while the clock is not known */
uint32_t usage_utc(uint64_t at);
/* A settled part as it is reported */
void usage_part_hour(const struct usage_part *part, struct usage_hour *hour);
/* What id has in a part: 1, or 0 when nothing */
int usage_part_app(const struct usage_part *part, unsigned id, struct usage_app *row);
int usage_part_thread(const struct usage_part *part, unsigned id, struct usage_thread *row);
int usage_part_waker(const struct usage_part *part, unsigned id, struct usage_waker *row);

/* The run column of a CPU rate, new or known, or the last one */
uint8_t usage_rate_id(uint32_t hz);

/* The id of a name, new or known, or USAGE_OTHER */
uint8_t usage_name_id(enum usage_name_kind kind, const char *name);
/* Whether id is what usage_name_id() gives for name */
bool usage_name_is(uint8_t id, const char *name);

/* Where the rows of an hour begin in their rings */
struct usage_marks {
	uint32_t apps, threads, wakers;
};
struct usage_marks usage_marks(void);
/* Write to the rings. An hour's rows are those from the marks on. */
void usage_put_hour(const struct usage_hour *hour, struct usage_marks from);
void usage_put_app(const struct usage_app *row);
void usage_put_thread(const struct usage_thread *row);
void usage_put_waker(const struct usage_waker *row);
void usage_put_event(const struct usage_event *event);
/* Give the events kept aside their time, and write them */
void usage_put_aside(void);

/*
 * From a thread.
 */

const char *usage_name(uint8_t id);
/* Count what the threads ran since the last time into the hour under way */
void usage_walk(void);

/*
 * Copy hour n and then its rows. The hour under way comes after the finished ones and has a row
 * for every id. False once the hour is gone.
 */
bool usage_get_hour(uint32_t n, struct usage_slot *slot);
/* 1, 0 for an id with nothing, -ERANGE when the row is gone, -EAGAIN when the hour just ended */
int usage_get_app(uint32_t n, const struct usage_slot *slot, unsigned i, struct usage_app *row);
int usage_get_thread(uint32_t n, const struct usage_slot *slot, unsigned i,
		     struct usage_thread *row);
int usage_get_waker(uint32_t n, const struct usage_slot *slot, unsigned i, struct usage_waker *row);
/* False once the event is gone */
bool usage_get_event(uint32_t n, struct usage_event *event);
#else
static inline void usage_begin(uint32_t session, uint32_t reset)
{
	(void)session;
	(void)reset;
}
static inline void usage_idle(bool deep, uint64_t us)
{
	(void)deep;
	(void)us;
}
static inline void usage_choice(unsigned reason)
{
	(void)reason;
}
static inline void usage_rate(uint32_t hz)
{
	(void)hz;
}
static inline void usage_wake(unsigned key)
{
	(void)key;
}
static inline void usage_battery(uint16_t mv, uint8_t pct)
{
	(void)mv;
	(void)pct;
}
#endif

#endif /* JANUS_TRACE_USAGE_CORE_H */
