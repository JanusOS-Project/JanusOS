// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder (docs/architecture/motion-recording.md, "Recording"): starts and stops it, tells it
 * what no other layer does, stores its pages and answers the command "record".
 *
 * The flash is read and written on a queue of its own, below every other thread: one job at a time,
 * which a command asks for, and the pages, whenever one is full. A full page comes from whoever
 * filled it, so the processor is awake; there is no timer. The command only reads, on the thread of
 * the link.
 */
#ifdef CONFIG_JANUS_RECORD
#include "record/record.h"
#include "record/record_hw.h"
#include "record/window.h"

#include "core/svc.h"
#include "health/outcome.h"
#include "trace/record.h"
#include "trace/report.h"

#include "datacenter/topics/power.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "janus_version.h"
#include "osal/irq.h"
#include "osal/log.h"
#include "osal/osal.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(svc, CONFIG_JANUS_SVC_LOG_LEVEL);

/* What a restart has cut off goes on once the screen is up: reading the window takes seconds */
#define RESUME_MS 5000U
/* The wall clock is told so often, and when it was set: a step against the uptime of more than this
 * is no drift */
#define CLOCK_EVERY_MS (15U * 60U * 1000U)
#define CLOCK_SLACK_MS 2000
/* Bytes an answer has as base64, a multiple of 3: with the line's end 1985 of the link's 2048 */
#define PIECE 1488U

#define BLOCK_BYTES (RECORD_BLOCK_PAGES * RECORD_PAGE)

enum job {
	JOB_NONE,
	JOB_RESUME,
	JOB_CHECK,
	JOB_START,
	JOB_MEMORY,
	JOB_STOP,
	JOB_ERASE,
	JOB_TRIAL,
};

static const char *const job_names[] = {
	[JOB_NONE] = "none",   [JOB_RESUME] = "resume", [JOB_CHECK] = "check",
	[JOB_START] = "start", [JOB_MEMORY] = "start",	[JOB_STOP] = "stop",
	[JOB_ERASE] = "erase", [JOB_TRIAL] = "trial",
};

static const char *const refusals[] = {
	[RECORD_FINE] = "none",		  [RECORD_CHIP] = "chip",
	[RECORD_TABLE] = "table",	  [RECORD_PROTECTION] = "protection",
	[RECORD_PARTITION] = "partition", [RECORD_MOUNT] = "mount",
	[RECORD_USED] = "used",		  [RECORD_READ] = "read",
};

static osal_workq_t s_queue;
static osal_work_t s_work, s_store;
/* Posted once the queue has done all that svc_stopping() waits for */
static osal_sem_t s_done;
/* One command at a time */
static osal_mutex_t s_lock;

/* The rest is the queue's, and only read by the command: numbers that change one by one */

/* The job asked for, until it is over */
static volatile enum job s_job;
static struct window s_window = { .block = CONFIG_JANUS_RECORD_BLOCKS };
/* The pages go to the flash, to be told apart from those that stay in memory */
static bool s_flash, s_stopping;
/* Why it ended: "no" if it did not */
static const char *s_ended = "never";
static uint32_t s_session, s_stored;
/* What the last job found, as lines */
static char s_report[1024];
static size_t s_said;

/* What was told last of what a session begins with; 0 or false to tell it again */
static bool s_tell_clock, s_tell_battery;

static uint8_t *put(uint8_t *to, uint32_t value, unsigned bytes)
{
	for (; bytes--; value >>= 8)
		*to++ = (uint8_t)value;
	return to;
}

/* ---- what is told from here */

static void on_tell(enum outcome_kind kind, uint32_t ms, uint16_t value, uint32_t extra)
{
	uint8_t data[8] = { (uint8_t)kind };

	put(put(&data[2], value, 2), extra, 4);
	record_mark(RECORD_OUTCOME, ms, data, sizeof(data));
}

static void on_batch(const struct motion_sample *samples, unsigned count, uint32_t first,
		     enum motion_boundary boundary)
{
	static uint32_t next;

	switch (boundary) {
	case MOTION_CONTINUE:
		record_motion(&samples->x, count, first, RECORD_NEXT);
		break;
	case MOTION_RESET:
		record_motion(&samples->x, count, first, RECORD_RESET);
		on_tell(OUTCOME_RESET, first, 0, first - next);
		break;
	case MOTION_RESUME:
		record_motion(&samples->x, count, first, RECORD_RESUME);
		on_tell(OUTCOME_RESUME, first, 0, first - next);
		break;
	}
	next = first + count * MOTION_SAMPLE_MS;
}

static struct outcome_watcher s_watcher = { .batch = on_batch, .tell = on_tell };

/* The minute that c was published for */
static void tell_clock(const struct dc_time_clock *c)
{
	static uint32_t told_epoch, told_ms;
	uint32_t epoch = c->epoch - c->epoch % 60, ms = c->minute_uptime_ms;
	int32_t step = (int32_t)((epoch - told_epoch) * 1000U - (ms - told_ms));
	static int16_t told_offset;
	uint8_t data[6];

	if (!s_tell_clock && ms - told_ms < CLOCK_EVERY_MS && step <= CLOCK_SLACK_MS &&
	    step >= -CLOCK_SLACK_MS && c->utc_offset_min == told_offset)
		return;
	s_tell_clock = false;
	told_epoch = epoch;
	told_ms = ms;
	told_offset = c->utc_offset_min;
	put(put(data, epoch, 4), (uint16_t)c->utc_offset_min, 2);
	record_mark(RECORD_CLOCK, ms, data, sizeof(data));
}

static void on_clock(const struct dc_topic *t, const void *payload, void *user)
{
	(void)t;
	(void)user;
	if (record_on())
		tell_clock(payload);
}

static void on_battery(const struct dc_topic *t, const void *payload, void *user)
{
	static uint8_t percent, charging;
	const struct dc_power_battery *b = payload;
	uint8_t data[4] = { b->percent, b->charging };

	(void)t;
	(void)user;
	if (!record_on() || (!s_tell_battery && b->percent == percent && b->charging == charging))
		return;
	s_tell_battery = false;
	percent = b->percent;
	charging = b->charging;
	put(&data[2], b->millivolts, 2);
	record_mark(RECORD_BATTERY, osal_time_ms(), data, sizeof(data));
}

static void on_ready(void)
{
	osal_work_submit(s_store);
}

/* A session begins: the pages before it are gone from memory */
static void begin(bool ring)
{
	struct dc_time_clock clock;
	struct dc_power_battery battery;
	struct dc_system_screen screen;
	const char *version = JANUS_VERSION_FULL;
	size_t len = strlen(version);

	record_begin(ring, on_ready);
	s_stored = 0;
	s_tell_clock = s_tell_battery = true;
	/* With the next batch, which both are for */
	s_watcher.screen = s_watcher.wrist = -1;
	record_mark(RECORD_START, osal_time_ms(), version,
		    len < RECORD_MARK_MAX ? len : RECORD_MARK_MAX);
	if (dc_read(&dc_time_clock, &clock, sizeof(clock)) == DC_OK)
		on_clock(&dc_time_clock, &clock, NULL);
	if (dc_read(&dc_power_battery, &battery, sizeof(battery)) == DC_OK)
		on_battery(&dc_power_battery, &battery, NULL);
	if (dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK)
		record_panel(screen.state == DC_SCREEN_ON);
}

/* ---- the queue */

/* Add a line to the report, and to the log */
static void say(const char *fmt, ...)
{
	char *line = &s_report[s_said];
	size_t room = sizeof(s_report) - s_said;
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(line, room, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n + 1 >= room) {
		*line = '\0';
		return;
	}
	LOG_INF("record: %s", line);
	line[n] = '\n';
	line[n + 1] = '\0';
	s_said += (size_t)n + 1;
}

/* The blocks of a kind as "704-706,720" or "none"; it ends in "..." if there is no room for all */
static const char *blocks_of(enum window_kind kind, char *out, size_t size)
{
	size_t len = 0;

	snprintf(out, size, "none");
	for (uint32_t from = 0, to; from < RECORD_BLOCKS; from = to) {
		for (to = from + 1; to < RECORD_BLOCKS && s_window.kind[to] == s_window.kind[from];)
			to++;
		if (s_window.kind[from] != kind)
			continue;
		/* ",704-793", the dots and the NUL */
		if (len + 12 > size) {
			snprintf(out + len, size - len, "...");
			break;
		}
		len += (size_t)snprintf(out + len, size - len, len ? ",%u" : "%u",
					(unsigned)(RECORD_WINDOW + from));
		if (to > from + 1)
			len += (size_t)snprintf(out + len, size - len, "-%u",
						(unsigned)(RECORD_WINDOW + to - 1));
	}
	return out;
}

static void say_kind(enum window_kind kind, const char *name)
{
	char blocks[80];

	if (s_window.count[kind])
		say("%s: %s", name, blocks_of(kind, blocks, sizeof(blocks)));
}

/* Look at everything, say what there is, and whether the flash can be used */
static bool check(void)
{
	struct record_chip chip;
	enum record_refusal refusal = record_hw_check(&chip);
	int rc;

	s_said = 0;
	s_report[0] = '\0';
	say("chip: id=%02x%02x%02x blocks=%u pages=%u page=%u spare=%u", chip.id[0], chip.id[1],
	    chip.id[2], (unsigned)chip.blocks, (unsigned)chip.pages, (unsigned)chip.page_size,
	    (unsigned)chip.spare_size);
	say("protection: %u of %u blocks open", (unsigned)chip.open, (unsigned)chip.blocks);
	say("table: %u blocks swapped", (unsigned)chip.swapped);
	say("user: at=0x%x size=0x%x mount=%d used=%u in_window=%u", (unsigned)chip.user_at,
	    (unsigned)chip.user_size, chip.mount, (unsigned)chip.used, (unsigned)chip.used_inside);
	if (chip.used_inside)
		say("user: first in the window: %u", (unsigned)chip.inside);
	if (refusal != RECORD_CHIP) {
		rc = window_scan(&s_window);
		say("window: %u-%u blank=%u recorded=%u torn=%u other=%u bad=%u",
		    (unsigned)RECORD_WINDOW, (unsigned)(RECORD_WINDOW + RECORD_BLOCKS - 1),
		    s_window.count[WINDOW_BLANK], s_window.count[WINDOW_OURS],
		    s_window.count[WINDOW_TORN], s_window.count[WINDOW_OTHER],
		    s_window.count[WINDOW_BAD]);
		say_kind(WINDOW_TORN, "torn");
		say_kind(WINDOW_OTHER, "other");
		say_kind(WINDOW_BAD, "bad");
		if (rc && refusal == RECORD_FINE)
			refusal = RECORD_READ;
	}
	say("refused: %s", refusals[refusal]);
	return refusal == RECORD_FINE;
}

#ifdef CONFIG_JANUS_RECORD_DAY
/* Store the pages that wait; the last one is marked as the end if it is */
static void store(bool all, bool ended)
{
	struct record_page *page;

	while (s_flash && (page = record_oldest(all)) != NULL) {
		struct record_counts counts;
		uint8_t flags = s_stored ? 0 : RECORD_FIRST;
		int rc;

		record_counts(&counts);
		if (ended && counts.end - counts.first == 1)
			flags |= RECORD_ENDED;
		rc = window_append(&s_window, page, s_session, flags);
		if (rc) {
			s_ended = rc == -ENOSPC ? "full" : "failed";
			LOG_ERR("record: stopped, page not stored (%d)", rc);
		} else {
			s_stored++;
			record_stored();
			if (s_window.flags & RECORD_FULL) {
				s_ended = "full";
				LOG_WRN("record: stopped, no room is left");
			}
		}
		if (rc || (s_window.flags & RECORD_FULL)) {
			record_end();
			s_flash = false;
		}
	}
}

static void on_pages(void *arg)
{
	(void)arg;
	store(s_stopping, false);
	if (s_stopping)
		osal_sem_post(s_done);
}

static void go_on(void)
{
	s_flash = true;
	s_session = s_window.session + 1;
	s_ended = "no";
	LOG_INF("record: session %u, %u pages free", (unsigned)s_session,
		(unsigned)window_free(&s_window));
	store(false, false);
}
#else
static void on_pages(void *arg)
{
	(void)arg;
	if (s_stopping)
		osal_sem_post(s_done);
}
#endif

/* Begin a session: in the flash if the window is right, else in memory */
static void start(bool memory)
{
#ifdef CONFIG_JANUS_RECORD_DAY
	if (!memory && check()) {
		if (window_free(&s_window)) {
			begin(false);
			go_on();
			return;
		}
		say("refused: full");
	}
#endif
	if (!memory)
		LOG_WRN("record: not to the flash, to memory");
	begin(true);
	s_session = 1;
	s_ended = "no";
}

static void stop(const char *why)
{
	if (!record_on())
		return;
	record_mark(RECORD_STOP, osal_time_ms(), NULL, 0);
	record_end();
	s_ended = why;
#ifdef CONFIG_JANUS_RECORD_DAY
	store(true, true);
	s_flash = false;
#endif
}

#ifdef CONFIG_JANUS_RECORD_DAY
/* After a start of the watch: go on with a recording that nobody has stopped */
static void resume(void)
{
	bool right = check();

	if (s_window.number && !(s_window.flags & (RECORD_ENDED | RECORD_FULL))) {
		if (right && window_free(&s_window))
			go_on();
		else
			start(true);
		return;
	}
	if (s_window.number)
		s_ended = s_window.flags & RECORD_FULL ? "full" : "stopped";
	/* What was kept is not wanted */
	record_begin(true, NULL);
	record_end();
}
#endif

#ifdef CONFIG_JANUS_RECORD_DAY
static void erase(void)
{
	int rc;

	if (!check())
		return;
	rc = window_erase(&s_window);
	if (rc < 0)
		say("erase: failed (%d)", rc);
	else
		say("erase: %d blocks erased, %u blank", rc, s_window.count[WINDOW_BLANK]);
}
#endif

#ifdef CONFIG_JANUS_RECORD_TRIAL
static void try_block(void)
{
	struct window_trial t;
	int rc;

	if (!check())
		return;
	rc = window_trial(&s_window, &t);
	say("trial: block=%u %s (%d)", (unsigned)RECORD_WINDOW, rc ? "failed" : "fine", rc);
	say("trial: erase_us=%u write_us=%u write_max_us=%u read_us=%u", (unsigned)t.erase_us,
	    (unsigned)t.write_us, (unsigned)t.write_max_us, (unsigned)t.read_us);
	say("trial: the block is %s",
	    s_window.kind[0] == WINDOW_BLANK ? "blank again" : "not blank");
}
#endif

static void on_job(void *arg)
{
	(void)arg;
	switch (s_job) {
	case JOB_CHECK:
		check();
		break;
	case JOB_START:
	case JOB_MEMORY:
		start(s_job == JOB_MEMORY);
		break;
	case JOB_STOP:
		stop("stopped");
		break;
#ifdef CONFIG_JANUS_RECORD_DAY
	case JOB_RESUME:
		resume();
		break;
#endif
#ifdef CONFIG_JANUS_RECORD_DAY
	case JOB_ERASE:
		erase();
		break;
#endif
#ifdef CONFIG_JANUS_RECORD_TRIAL
	case JOB_TRIAL:
		try_block();
		break;
#endif
	default:
		break;
	}
	s_job = JOB_NONE;
}

/* ---- the command, one at a time */

/*
 * A page of the window, or of the memory, whose pages count on in blocks from 0, which stay below
 * the window's for a week: 1 if it is there, else 0 and all 0xff
 */
static int read_page(uint32_t block, uint32_t page, struct record_page *to)
{
	int there;

	if (block < RECORD_WINDOW) {
		uint32_t n = block * RECORD_BLOCK_PAGES + page;
		struct record_counts counts;

		record_counts(&counts);
		there = record_copy(n, to);
		if (there)
			window_seal(to, 1, n + 1,
				    (n ? 0 : RECORD_FIRST) |
					    (!record_on() && n + 1 == counts.end ? RECORD_ENDED :
										   0));
	} else {
		there = record_hw_read(block, page, to);
		if (there < 0 && there != -EBADMSG)
			return there;
	}
	/* What cannot be read is not the same each time */
	if (there <= 0)
		memset(to, 0xff, sizeof(*to));
	return there > 0;
}

static bool block_there(uint32_t block)
{
	return block < RECORD_WINDOW + RECORD_BLOCKS;
}

/* A decimal number and what follows it, or NULL */
static const char *number(const char *text, uint32_t *n)
{
	const char *at = text;

	for (*n = 0; *at >= '0' && *at <= '9' && *n < 1000000; at++)
		*n = *n * 10 + (uint32_t)(*at - '0');
	return at == text ? NULL : at;
}

/* "sum BLOCK": the pages up to the last that holds something, and their CRC-32 */
static int sum(const char *args, char *out, size_t size)
{
	static struct record_page page;
	uint32_t block, pages = 0, crc = 0, all = 0;

	args = number(args, &block);
	if (!args || *args || !block_there(block))
		return -EINVAL;
	for (uint32_t i = 0; i < RECORD_BLOCK_PAGES; i++) {
		int rc = read_page(block, i, &page);

		if (rc < 0)
			return rc;
		all = record_hw_crc(all, &page, sizeof(page));
		if (rc) {
			pages = i + 1;
			crc = all;
		}
	}
	return snprintf(out, size, "block=%u pages=%u crc=%08x\n", (unsigned)block, (unsigned)pages,
			(unsigned)crc);
}

/* "read BLOCK OFFSET": the bytes from there on as base64, to the block's end at most */
static int read(const char *args, char *out, size_t size)
{
	static struct record_page page;
	static uint8_t piece[PIECE];
	uint32_t block, at, len = 0;
	int n;

	args = number(args, &block);
	if (!args || *args++ != ' ' || !block_there(block))
		return -EINVAL;
	args = number(args, &at);
	if (!args || *args || at >= BLOCK_BYTES)
		return -EINVAL;
	while (len < sizeof(piece) && at < BLOCK_BYTES) {
		uint32_t in = at % RECORD_PAGE, part = RECORD_PAGE - in;
		int rc = read_page(block, at / RECORD_PAGE, &page);

		if (rc < 0)
			return rc;
		if (part > sizeof(piece) - len)
			part = (uint32_t)sizeof(piece) - len;
		memcpy(&piece[len], (const uint8_t *)&page + in, part);
		len += part;
		at += part;
	}
	n = record_hw_text(piece, len, out, size);
	if (n < 0 || (size_t)n + 1 >= size)
		return -ENOSPC;
	out[n++] = '\n';
	out[n] = '\0';
	return n;
}

static int status(char *out, size_t size)
{
	struct record_counts counts;
	enum job job = s_job;
	char flash[400], memory[24] = "none";
	int n;

	record_counts(&counts);
	if (counts.end > counts.first && !s_flash)
		snprintf(memory, sizeof(memory), "%u-%u",
			 (unsigned)(counts.first / RECORD_BLOCK_PAGES),
			 (unsigned)((counts.end - 1) / RECORD_BLOCK_PAGES));
	n = snprintf(out, size,
		     "state=%s job=%s to=%s ended=%s session=%u pages=%u waiting=%u lost=%u "
		     "errors=%u free=%u memory=%s flash=%s\n",
		     job != JOB_NONE ? "busy" :
		     record_on()     ? "recording" :
				       "idle",
		     job_names[job],
		     !record_on() ? "none" :
		     s_flash	  ? "flash" :
				    "memory",
		     s_ended, (unsigned)s_session, (unsigned)(s_flash ? s_stored : counts.end),
		     (unsigned)(s_flash ? counts.end - counts.first : 0), (unsigned)counts.lost,
		     (unsigned)s_window.errors, (unsigned)window_free(&s_window), memory,
		     blocks_of(WINDOW_OURS, flash, sizeof(flash)));
	/* A report is read when it is whole */
	if (n >= 0 && (size_t)n < size && job == JOB_NONE)
		n += snprintf(out + n, size - (size_t)n, "%s", s_report);
	return n >= 0 && (size_t)n < size ? n : -ENOSPC;
}

static int ask(enum job job)
{
	if (s_job != JOB_NONE)
		return -EBUSY;
	s_job = job;
	return osal_work_submit(s_work) < 0 ? -EIO : 0;
}

/* What follows a command's name and one space, "" for nothing; NULL if it is another command */
static const char *after(const char *line, const char *name)
{
	size_t len = strlen(name);

	if (strncmp(line, name, len) || (line[len] && line[len] != ' '))
		return NULL;
	return line + len + (line[len] == ' ');
}

static int answer(const char *line, char *out, size_t size)
{
	const char *args = after(line, "record"), *rest;

	if (!args)
		return -EINVAL;
	if (!*args)
		return status(out, size);
	rest = after(args, "sum");
	if (rest)
		return sum(rest, out, size);
	rest = after(args, "read");
	if (rest)
		return read(rest, out, size);
	if (!strcmp(args, "stop"))
		return ask(JOB_STOP);
	/* What the others do to the window is for a recorder at rest */
	if (record_on())
		return strcmp(args, "check") && strcmp(args, "start") &&
				       strcmp(args, "start memory") && !after(args, "erase") &&
				       !after(args, "trial") ?
			       -EINVAL :
			       -EBUSY;
	if (!strcmp(args, "check"))
		return ask(JOB_CHECK);
	if (!strcmp(args, "start"))
		return ask(JOB_START);
	if (!strcmp(args, "start memory"))
		return ask(JOB_MEMORY);
#ifdef CONFIG_JANUS_RECORD_DAY
	rest = after(args, "erase");
	if (rest) {
		char window[16];

		snprintf(window, sizeof(window), "%u-%u", (unsigned)RECORD_WINDOW,
			 (unsigned)(RECORD_WINDOW + RECORD_BLOCKS - 1));
		return strcmp(rest, window) ? -EINVAL : ask(JOB_ERASE);
	}
#endif
#ifdef CONFIG_JANUS_RECORD_TRIAL
	rest = after(args, "trial");
	if (rest) {
		uint32_t block;

		rest = number(rest, &block);
		return !rest || *rest || block != RECORD_WINDOW ? -EINVAL : ask(JOB_TRIAL);
	}
#endif
	return -EINVAL;
}

static int run(const char *line, char *out, size_t size)
{
	int rc;

	if (!size)
		return -ENOSPC;
	out[0] = '\0';
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	rc = answer(line, out, size);
	osal_mutex_unlock(s_lock);
	return rc;
}

static struct trace_command s_command = { .name = "record", .run = run };

int record_service_start(void)
{
	s_queue = osal_workq_create("record", CONFIG_JANUS_RECORD_STACK_SIZE,
				    CONFIG_JANUS_RECORD_PRIO);
	s_lock = osal_mutex_create();
	s_done = osal_sem_create(0, 1);
	if (s_queue == NULL || s_lock == NULL || s_done == NULL)
		return -1;
	s_work = osal_work_create(s_queue, on_job, NULL);
	s_store = osal_work_create(s_queue, on_pages, NULL);
	if (s_work == NULL || s_store == NULL)
		return -1;
	if (dc_subscribe(&dc_time_clock, svc_system_ex(), on_clock, NULL) == NULL ||
	    dc_subscribe(&dc_power_battery, svc_system_ex(), on_battery, NULL) == NULL) {
		LOG_ERR("record: cannot subscribe to the clock and the battery");
		return -1;
	}
	outcome_watch(&s_watcher);
#ifdef CONFIG_JANUS_RECORD_DAY
	/* Keep everything from here on, for the recording that may go on */
	begin(false);
	s_job = JOB_RESUME;
	osal_work_schedule(s_work, RESUME_MS);
#endif
	trace_command_add(&s_command);
	return 0;
}

void record_service_stopping(uint32_t wait_ms)
{
	if (!record_on())
		return;
	record_flush();
	s_stopping = true;
	osal_work_submit(s_store);
	if (osal_sem_wait(s_done, wait_ms) != OSAL_OK)
		LOG_WRN("record: the flash takes too long, the last pages are not stored");
}
#endif
