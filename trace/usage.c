// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Count the states and units of the hour under way, and end it when the clock says so. A state's
 * time is added up when anything it is shared out by changes, never by a timer.
 */
#ifdef CONFIG_JANUS_USAGE
#include "usage_core.h"
#include "trace/idle.h"
#include "trace/power.h"
#include "osal/irq.h"
#include "osal/thread.h"
#include "osal/time.h"

#include <string.h>

/* The clock moved by more than this was set; less is its drift */
#define CLOCK_SLACK_MS 2000
/* An hour that starts this late still starts with its hour */
#define LATE_S 2
/* A tick this much before a thread's deadline is the one that ends its wait */
#define TICK_SLACK_US 1000

struct usage_core usage;

/* The columns that count the time in a state, at level 1 and above it */
static const uint8_t state_cols[USAGE_STATES][2] = {
	[USAGE_PANEL] = { COL_LIT_MS, COL_LIT_MS },
	[USAGE_TOUCH] = { COL_TOUCH_MS, COL_TOUCH_MS },
	[USAGE_MOTION] = { COL_MOTION_MS, COL_MOTION_MS },
	[USAGE_MOTOR] = { COL_MOTOR_MS, COL_MOTOR_MS },
	[USAGE_ADVERTISING] = { COL_ADV_SLOW_MS, COL_ADV_FAST_MS },
	[USAGE_CONNECTION] = { COL_CONN_IDLE_MS, COL_CONN_FAST_MS },
	[USAGE_SUPPLY] = { COL_SUPPLY_MS, COL_SUPPLY_MS },
};

/* The columns of the units. The graphics unit's time is kept in 64 bits instead. */
static const uint8_t unit_cols[USAGE_UNITS] = {
	[USAGE_GPU_US] = COL_GPU_US,
	[USAGE_FRAMES] = COL_FRAMES,
	[USAGE_SENT] = COL_SENT,
	[USAGE_RECEIVED] = COL_RECEIVED,
	[USAGE_FLASH_READ] = COL_FLASH_READ,
	[USAGE_FLASH_WRITTEN] = COL_FLASH_WRITTEN,
	[USAGE_FLASH_ERASED] = COL_FLASH_ERASED,
	[USAGE_RAISES] = COL_RAISES,
};

/* The light waits by the idle policy's reasons */
static const uint8_t shallow_of[PMON_REASONS] = {
	[PMON_UNCALIBRATED] = SHALLOW_OTHER,   [PMON_WINDOW] = SHALLOW_TIMER,
	[PMON_NO_RETENTION] = SHALLOW_OTHER,   [PMON_FLOOR] = SHALLOW_TIMER,
	[PMON_CONSTRAINT] = SHALLOW_DEVICE,    [PMON_RADIO_ACTIVE] = SHALLOW_RADIO,
	[PMON_TRANSITION_COST] = SHALLOW_COST, [PMON_PREDICTED] = SHALLOW_COST,
	[PMON_RETAIN] = SHALLOW_OTHER,
};

static struct usage_part *open_part(void)
{
	return &usage.part[usage.open];
}

static bool dark(void)
{
	return !usage.level[USAGE_PANEL];
}

/* What is in front; the first one told also takes what was lit before it */
static struct usage_tally *front(void)
{
	return &open_part()->apps[usage.fronted ? usage.front : USAGE_OTHER];
}

static uint32_t clip(uint64_t value)
{
	return value < UINT32_MAX ? (uint32_t)value : UINT32_MAX;
}

/*
 * The 32-bit uptime carried on past its wrap, which takes a call every 49 days: every minute of
 * the clock is one.
 */
static uint64_t uptime(void)
{
	uint32_t step = osal_time_ms() - (uint32_t)usage.now;

	if (step <= INT32_MAX)
		usage.now += step;
	return usage.now;
}

uint64_t usage_settle(void)
{
	struct usage_part *part = open_part();
	struct usage_tally *tally = front();
	uint64_t now = uptime();
	uint32_t ms = clip(now - usage.settled);
	unsigned lit = usage.level[USAGE_PANEL];
	int64_t ran;

	for (unsigned i = 0; ms && i < USAGE_STATES; i++) {
		if (usage.level[i])
			part->hour.v[state_cols[i][usage.level[i] > 1]] += ms;
	}
	part->light += (uint64_t)lit * ms;
	if (lit) {
		tally->light += (uint64_t)lit * ms;
		tally->lit_ms += ms;
	}
	usage.settled = now;

	/*
	 * Awake is what was not slept. A sleep may be told before the uptime has it, so the
	 * difference can shrink for a moment; what is counted never does.
	 */
	ran = (int64_t)(now * 1000 - usage.asleep_us - usage.awake_us);
	if (ran > 0) {
		usage.awake_us += ran;
		part->run_us[usage.rate] += ran;
		if (lit) {
			tally->run_us += ran;
			tally->mcycles += (uint64_t)ran * (usage.hz[usage.rate] / 1000);
		}
	}
	return now;
}

uint32_t usage_utc(uint64_t at)
{
	return usage.clocked ? (uint32_t)((usage.base_ms + (int64_t)at) / 1000) : 0;
}

static void tell(enum usage_event_kind kind, uint32_t detail, int32_t extra, uint64_t at,
		 uint32_t ms)
{
	struct usage_event event = { .ms = ms, .kind = kind, .detail = detail, .extra = extra };

	if (usage.restored && usage.clocked) {
		event.utc = usage_utc(at);
		usage_put_event(&event);
	} else if (usage.aside_count < USAGE_ASIDE) {
		usage.aside[usage.aside_count++] = (struct usage_early_event){ at, event };
	}
}

void usage_put_aside(void)
{
	for (unsigned i = 0; i < usage.aside_count; i++) {
		usage.aside[i].event.utc = usage_utc(usage.aside[i].at);
		usage_put_event(&usage.aside[i].event);
	}
	usage.aside_count = 0;
}

static void front_begins(uint64_t now)
{
	usage.front_since = now;
	front()->visits++;
}

static void front_ends(uint64_t now)
{
	tell(EVENT_FRONT, usage.fronted ? usage.front : USAGE_OTHER, 0, usage.front_since,
	     clip(now - usage.front_since));
}

static void lit_begins(uint64_t now)
{
	usage.lit_since = usage.last_input = now;
	usage.source = usage.key;
	usage.key = 0;
	usage.end = USAGE_END_OTHER;
	usage.inputs = 0;
	/* The columns are in the order of enum pmon_key */
	open_part()->hour.v[usage.source ? COL_WAKE_CROWN + usage.source - PMON_CROWN :
					   COL_WAKE_OTHER]++;
	front_begins(now);
}

static void lit_ends(uint64_t now)
{
	uint32_t *v = open_part()->hour.v;
	uint32_t inputs = usage.inputs < LIT_INPUTS_MAX ? usage.inputs : LIT_INPUTS_MAX;
	uint64_t idle_since = usage.last_input;

	front_ends(now);
	tell(EVENT_LIT, LIT_DETAIL(usage.source, (uint32_t)usage.end, inputs),
	     (int32_t)clip(now - idle_since), usage.lit_since, clip(now - usage.lit_since));
	/* What is in front now has only its own part of it */
	if (idle_since < usage.front_since)
		idle_since = usage.front_since;
	front()->tail_ms += clip(now - idle_since);
	if (usage.source == PMON_WRIST && !usage.inputs) {
		v[COL_UNUSED]++;
		v[COL_UNUSED_MS] += clip(now - usage.lit_since);
	}
}

void usage_set(enum usage_state what, unsigned level)
{
	osal_irq_state_t lock;
	uint64_t now;
	unsigned old;

	if ((unsigned)what >= USAGE_STATES)
		return;
	/* A state has one owner, so what it told last can be read as it is */
	if (usage.level[what] == level && usage.sources & 1U << what)
		return;
	lock = osal_irq_lock();
	usage.sources |= 1U << what;
	old = usage.level[what];
	if (old != level) {
		/* What the threads ran up to now they ran lit, or in the dark */
		if (what == USAGE_PANEL && (!old || !level))
			usage_walk();
		now = usage_settle();
		if (what == USAGE_PANEL && !level)
			lit_ends(now);
		usage.level[what] = level;
		if (what == USAGE_PANEL && !old)
			lit_begins(now);
		if (what == USAGE_SUPPLY)
			tell(EVENT_SUPPLY, level, usage.mv, now, 0);
	}
	osal_irq_unlock(lock);
}

void usage_add(enum usage_unit what, uint32_t n)
{
	osal_irq_state_t lock;

	if ((unsigned)what >= USAGE_UNITS)
		return;
	lock = osal_irq_lock();
	usage.sources |= 1U << (USAGE_STATES + what);
	if (what != USAGE_GPU_US) {
		open_part()->hour.v[unit_cols[what]] += n;
		if (what == USAGE_FRAMES && usage.level[USAGE_PANEL])
			front()->frames += n;
	} else {
		open_part()->gpu_us += n;
		if (usage.level[USAGE_PANEL])
			front()->gpu_us += n;
	}
	osal_irq_unlock(lock);
}

void usage_front(const char *name)
{
	osal_irq_state_t lock = osal_irq_lock();
	uint8_t id = usage_name_id(USAGE_APP, name);
	bool lit = usage.level[USAGE_PANEL];
	struct usage_tally *before = front();
	uint64_t now;

	if (!usage.fronted) {
		/* It was in front all along, before anybody could say so */
		usage.fronted = true;
		usage.front = id;
		if (front() != before) {
			*front() = *before;
			*before = (struct usage_tally){ 0 };
		}
	} else if (id != usage.front) {
		now = usage_settle();
		if (lit)
			front_ends(now);
		usage.front = id;
		if (lit)
			front_begins(now);
	}
	osal_irq_unlock(lock);
}

void usage_input(void)
{
	osal_irq_state_t lock = osal_irq_lock();

	if (usage.level[USAGE_PANEL]) {
		usage.inputs++;
		usage.last_input = uptime();
		usage.end = USAGE_END_OTHER;
		if (front()->inputs < UINT16_MAX)
			front()->inputs++;
	}
	osal_irq_unlock(lock);
}

void usage_ended(enum usage_end why)
{
	usage.end = why;
}

void usage_build(const char *version)
{
	osal_irq_state_t lock = osal_irq_lock();

	usage.build = usage_name_id(USAGE_BUILD, version);
	usage.built = true;
	osal_irq_unlock(lock);
}

void usage_begin(uint32_t session, uint32_t reset)
{
	osal_irq_state_t lock = osal_irq_lock();

	usage.session = session;
	if (!usage.hz[0])
		usage.hz[0] = osal_cpu_hz();
	tell(EVENT_START, reset & 0xFFFFFFF, (int32_t)session, uptime(), 0);
	osal_irq_unlock(lock);
}

void usage_choice(unsigned reason)
{
	usage.shallow = reason < PMON_REASONS ? shallow_of[reason] : SHALLOW_OTHER;
}

void usage_deadline(const char *thread, uint64_t us)
{
	usage.waiting = thread;
	usage.waiting_us = us;
}

void usage_woken(enum usage_by by, const char *device)
{
	usage.cause = by;
	usage.device = device;
}

/* usage_name_id() without its search, for a text that was at the same address before */
static uint8_t seen_id(enum usage_name_kind kind, const char *text)
{
	unsigned i = (uintptr_t)text / 4 % (sizeof(usage.seen) / sizeof(usage.seen[0]));

	if (usage.seen[i].text != text || usage.seen[i].kind != kind ||
	    !usage_name_is(usage.seen[i].id, text)) {
		usage.seen[i].text = text;
		usage.seen[i].kind = kind;
		usage.seen[i].id = usage_name_id(kind, text);
	}
	return usage.seen[i].id;
}

/* The name of what ended a wait of us */
static uint8_t waker(uint64_t us)
{
	switch (usage.cause) {
	case USAGE_BY_DEADLINE:
	case USAGE_BY_TICK:
		if (usage.waiting &&
		    (usage.cause == USAGE_BY_DEADLINE || us + TICK_SLACK_US >= usage.waiting_us))
			return seen_id(USAGE_WAIT, usage.waiting);
		return seen_id(USAGE_WAKE, "timer");
	case USAGE_BY_DEVICE:
		return seen_id(USAGE_IRQ, usage.device);
	case USAGE_BY_SEVERAL:
		return seen_id(USAGE_WAKE, "several");
	default:
		return seen_id(USAGE_WAKE, "unknown");
	}
}

void usage_idle(bool deep, uint64_t us)
{
	struct usage_part *part = open_part();
	uint16_t *wakes;

	usage.asleep_us += us;
	if (deep) {
		part->deep_us += us;
		part->hour.v[COL_DEEP_N]++;
	} else {
		part->idle_us += us;
	}
	if (dark()) {
		wakes = &part->wakes[waker(us)][deep];
		if (*wakes < UINT16_MAX)
			(*wakes)++;
		if (deep)
			part->dark_deep_us += us;
		else
			part->shallow_us[usage.shallow < USAGE_SHALLOW ? usage.shallow :
									 SHALLOW_OTHER] += us;
	}
	usage.shallow = SHALLOW_OTHER;
	usage.cause = USAGE_BY_UNKNOWN;
	usage.waiting = NULL;
}

uint8_t usage_rate_id(uint32_t hz)
{
	uint8_t id = 0;

	while (id < USAGE_RATES - 1 && usage.hz[id] && usage.hz[id] != hz)
		id++;
	if (!usage.hz[id])
		usage.hz[id] = hz;
	return id;
}

void usage_rate(uint32_t hz)
{
	osal_irq_state_t lock = osal_irq_lock();
	uint8_t id = usage_rate_id(hz);

	if (id != usage.rate) {
		usage_settle();
		usage.rate = id;
	}
	osal_irq_unlock(lock);
}

void usage_wake(unsigned key)
{
	osal_irq_state_t lock = osal_irq_lock();

	if (key < PMON_SOURCES)
		usage.key = key;
	osal_irq_unlock(lock);
}

void usage_battery(uint16_t mv, uint8_t pct)
{
	osal_irq_state_t lock = osal_irq_lock();
	uint32_t *v = open_part()->hour.v;

	if (!v[COL_MV0]) {
		v[COL_MV0] = mv;
		v[COL_PCT0] = pct;
	}
	v[COL_MV1] = mv;
	v[COL_PCT1] = pct;
	usage.mv = mv;
	usage.pct = pct;
	osal_irq_unlock(lock);
}

/* Hours since 1970, local time */
static uint32_t hour_number(uint32_t utc, int offset_min)
{
	return (uint32_t)(((int64_t)utc + offset_min * 60) / 3600);
}

/* When a part starts by the clock as it is known now */
static void stamp(struct usage_part *part, uint32_t utc)
{
	part->hour.utc = utc;
	part->hour.offset_min = usage.offset_min;
	part->number = hour_number(utc, usage.offset_min);
}

void usage_part_hour(const struct usage_part *part, struct usage_hour *hour)
{
	*hour = part->hour;
	hour->v[COL_SPAN_MS] = clip(usage.settled - part->began);
	hour->v[COL_LIGHT] = clip(part->light / 1000);
	for (unsigned i = 0; i < USAGE_RATES; i++)
		hour->v[COL_RUN_MS + i] = clip(part->run_us[i] / 1000);
	hour->v[COL_IDLE_MS] = clip(part->idle_us / 1000);
	hour->v[COL_DEEP_MS] = clip(part->deep_us / 1000);
	hour->v[COL_DARK_DEEP_MS] = clip(part->dark_deep_us / 1000);
	hour->v[COL_GPU_US] = clip(part->gpu_us);
	for (unsigned i = 0; i < USAGE_SHALLOW; i++)
		hour->v[COL_WAIT_MS + i] = clip(part->shallow_us[i] / 1000);
	hour->v[COL_BUILD] = usage.built ? usage.build : USAGE_OTHER;
	if (!usage.clocked)
		hour->flags |= USAGE_UNSET;
	else if (((int64_t)hour->utc + hour->offset_min * 60) % 3600 > LATE_S)
		hour->flags |= USAGE_LATE;
}

int usage_part_app(const struct usage_part *part, unsigned id, struct usage_app *row)
{
	const struct usage_tally *tally = &part->apps[id];

	if (!tally->visits && !tally->lit_ms)
		return 0;
	*row = (struct usage_app){
		.lit_ms = tally->lit_ms,
		.light = clip(tally->light / 1000),
		.run_ms = clip(tally->run_us / 1000),
		.kcycles = clip(tally->mcycles / 1000000),
		.gpu_us = clip(tally->gpu_us),
		.frames = tally->frames,
		.tail_ms = tally->tail_ms,
		.visits = tally->visits,
		.inputs = tally->inputs,
		.id = id,
	};
	return 1;
}

/*
 * The idle thread has what no other thread ran of the time awake: the way to sleep and back, the
 * interrupts that come meanwhile, and the threads that ended within the hour.
 */
static uint64_t rest(uint64_t all, const struct usage_part *part, bool in_dark)
{
	uint64_t others = 0;

	for (unsigned i = 0; i < USAGE_IDS; i++)
		others += part->cycles[i][in_dark];
	return all > others ? all - others : 0;
}

int usage_part_thread(const struct usage_part *part, unsigned id, struct usage_thread *row)
{
	uint64_t lit = part->cycles[id][0], in_dark = part->cycles[id][1];

	if (usage.idle_known && id == usage.idle_id) {
		uint64_t all = 0;

		lit = 0;
		for (unsigned i = 0; i < USAGE_RATES; i++)
			all += part->run_us[i] * (usage.hz[i] / 1000) / 1000;
		for (unsigned i = 0; i < USAGE_IDS; i++)
			lit += part->apps[i].mcycles / 1000;
		in_dark = rest(all > lit ? all - lit : 0, part, true);
		lit = rest(lit, part, false);
	}
	if (lit + in_dark < 1000)
		return 0;
	*row = (struct usage_thread){ clip((lit + in_dark) / 1000), clip(in_dark / 1000), id };
	return 1;
}

int usage_part_waker(const struct usage_part *part, unsigned id, struct usage_waker *row)
{
	const uint16_t *wakes = part->wakes[id];

	if (!wakes[0] && !wakes[1])
		return 0;
	*row = (struct usage_waker){
		.deep = wakes[1],
		.idle = wakes[0],
		.id = id,
		.kind = id < CONFIG_JANUS_USAGE_NAMES ? usage.names[id].kind : USAGE_WAKE,
	};
	return 1;
}

static struct usage_task *task_of(const struct osal_thread_use *use)
{
	struct usage_task *unused = NULL;

	for (unsigned i = 0; i < USAGE_TASKS; i++) {
		struct usage_task *task = &usage.tasks[i];

		if (task->thread == use->thread) {
			/* Another thread in the place of one that ended starts anew */
			if (use->cycles >= task->cycles && usage_name_is(task->id, use->name))
				return task;
			unused = task;
			break;
		}
		if (!task->thread && !unused)
			unused = task;
	}
	if (unused)
		*unused = (struct usage_task){
			.thread = use->thread,
			.id = usage_name_id(USAGE_THREAD, use->name),
		};
	return unused;
}

/* One thread of a walk. One too many to follow stays in the rest. */
static void add_thread(const struct osal_thread_use *use, void *arg)
{
	struct usage_part *part = arg;
	struct usage_task *task = task_of(use);

	if (!task)
		return;
	task->walk = usage.walk;
	if (use->idle) {
		usage.idle_known = true;
		usage.idle_id = task->id;
	} else {
		part->cycles[task->id][!usage.level[USAGE_PANEL]] += use->cycles - task->cycles;
	}
	task->cycles = use->cycles;
}

void usage_walk(void)
{
	osal_irq_state_t lock = osal_irq_lock();

	usage.walk++;
	osal_thread_usage(add_thread, open_part());
	for (unsigned i = 0; i < USAGE_TASKS; i++) {
		if (usage.tasks[i].walk != usage.walk)
			usage.tasks[i].thread = NULL;
	}
	osal_irq_unlock(lock);
}

/* End the hour under way. The next one starts at utc at the earliest. */
static void roll(unsigned flags, uint32_t utc)
{
	struct usage_part *done = open_part(), *next = &usage.part[!usage.open];
	struct usage_marks from = usage_marks();
	struct usage_hour hour;
	struct usage_app app;
	struct usage_thread thread;
	struct usage_waker woke;
	osal_irq_state_t lock;

	usage_walk();
	/* Nobody looks at the other part between two of these */
	memset(next, 0, sizeof(*next));

	lock = osal_irq_lock();
	next->began = usage_settle();
	usage_part_hour(done, &hour);
	hour.flags |= flags;
	next->hour.v[COL_MV0] = next->hour.v[COL_MV1] = usage.mv;
	next->hour.v[COL_PCT0] = next->hour.v[COL_PCT1] = usage.pct;
	if (usage.clocked) {
		uint32_t now = usage_utc(next->began);

		stamp(next, now > utc ? now : utc);
	}
	usage.open = !usage.open;
	usage.closing = true;
	osal_irq_unlock(lock);

	for (unsigned i = 0; i < USAGE_IDS; i++) {
		if (!usage_part_app(done, i, &app))
			continue;
		lock = osal_irq_lock();
		usage_put_app(&app);
		osal_irq_unlock(lock);
	}
	for (unsigned i = 0; i < USAGE_IDS; i++) {
		if (!usage_part_thread(done, i, &thread))
			continue;
		lock = osal_irq_lock();
		usage_put_thread(&thread);
		osal_irq_unlock(lock);
	}
	for (unsigned i = 0; i < USAGE_IDS; i++) {
		if (!usage_part_waker(done, i, &woke))
			continue;
		lock = osal_irq_lock();
		usage_put_waker(&woke);
		osal_irq_unlock(lock);
	}

	lock = osal_irq_lock();
	usage_put_hour(&hour, from);
	usage.closing = false;
	osal_irq_unlock(lock);
}

void usage_clock(uint32_t utc, int offset_min, uint32_t began_ms)
{
	osal_irq_state_t lock = osal_irq_lock();
	uint64_t now = uptime();
	int64_t base = (int64_t)utc * 1000 - (int64_t)now + (int32_t)((uint32_t)now - began_ms);
	int64_t moved = usage.clocked ? base - usage.base_ms : 0;
	bool first = !usage.clocked;
	bool set = moved > CLOCK_SLACK_MS || moved < -CLOCK_SLACK_MS;
	bool early = set || (!first && offset_min != usage.offset_min);
	bool ends;

	usage.base_ms = base;
	usage.offset_min = offset_min;
	usage.clocked = true;
	/* Until an hour can end, it starts by the clock that is known best */
	if (first || !usage.restored)
		stamp(open_part(), usage_utc(open_part()->began));
	if (first && usage.restored)
		usage_put_aside();
	if (set)
		tell(EVENT_CLOCK, 0, (int32_t)((moved + (moved > 0 ? 500 : -500)) / 1000), now, 0);
	ends = usage.restored && (early || hour_number(utc, offset_min) > open_part()->number);
	osal_irq_unlock(lock);
	if (ends)
		roll(early ? USAGE_EARLY : 0, utc);
}

void usage_close(void)
{
	osal_irq_state_t lock = osal_irq_lock();
	bool ends = usage.restored;
	uint64_t now;

	if (ends && usage.level[USAGE_PANEL]) {
		/* Should the watch stay on, the stretch goes on as another without a wake */
		now = usage_settle();
		lit_ends(now);
		usage.lit_since = usage.front_since = usage.last_input = now;
		usage.source = 0;
		usage.inputs = 0;
	}
	if (ends)
		usage_put_aside();
	osal_irq_unlock(lock);
	if (ends)
		roll(USAGE_EARLY, 0);
}
#endif
