// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The diary as text, a page at a time: the summary, the names and the tables of
 * docs/architecture/power-usage.md. Nothing is formatted with interrupts locked.
 */
#ifdef CONFIG_JANUS_USAGE
#include "usage_core.h"
#include "osal/irq.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* The format of the text. New columns and keys do not change it: readers go by their names. */
#define VERSION 1

/* An answer under way, whole lines only */
struct page {
	char *out;
	size_t size, len;
	/* A line did not fit any more */
	bool full;
};

static const char *const col_names[USAGE_COLS] = {
	[COL_SPAN_MS] = "span_ms",
	[COL_MV0] = "mv0",
	[COL_MV1] = "mv1",
	[COL_PCT0] = "pct0",
	[COL_PCT1] = "pct1",
	[COL_SUPPLY_MS] = "supply_ms",
	[COL_LIT_MS] = "lit_ms",
	[COL_LIGHT] = "light",
	[COL_FRAMES] = "frames",
	[COL_RUN_MS] = "run0_ms",
	[COL_RUN_MS + 1] = "run1_ms",
	[COL_RUN_MS + 2] = "run2_ms",
	[COL_RUN_MS + 3] = "run3_ms",
	[COL_IDLE_MS] = "idle_ms",
	[COL_DEEP_MS] = "deep_ms",
	[COL_DEEP_N] = "deep_n",
	[COL_GPU_US] = "gpu_us",
	[COL_TOUCH_MS] = "touch_ms",
	[COL_MOTION_MS] = "motion_ms",
	[COL_MOTOR_MS] = "motor_ms",
	[COL_ADV_SLOW_MS] = "adv_slow_ms",
	[COL_ADV_FAST_MS] = "adv_fast_ms",
	[COL_CONN_IDLE_MS] = "conn_idle_ms",
	[COL_CONN_FAST_MS] = "conn_fast_ms",
	[COL_SENT] = "sent",
	[COL_RECEIVED] = "received",
	[COL_FLASH_READ] = "flash_read",
	[COL_FLASH_WRITTEN] = "flash_written",
	[COL_FLASH_ERASED] = "flash_erased",
	[COL_WAKE_CROWN] = "wake_crown",
	[COL_WAKE_LOWER] = "wake_lower",
	[COL_WAKE_TOUCH] = "wake_touch",
	[COL_WAKE_WRIST] = "wake_wrist",
	[COL_WAKE_OTHER] = "wake_other",
	[COL_RAISES] = "raises",
	[COL_UNUSED] = "unused",
	[COL_UNUSED_MS] = "unused_ms",
	[COL_DARK_DEEP_MS] = "dark_deep_ms",
	[COL_WAIT_MS + SHALLOW_TIMER] = "wait_timer_ms",
	[COL_WAIT_MS + SHALLOW_RADIO] = "wait_radio_ms",
	[COL_WAIT_MS + SHALLOW_DEVICE] = "wait_device_ms",
	[COL_WAIT_MS + SHALLOW_COST] = "wait_cost_ms",
	[COL_WAIT_MS + SHALLOW_OTHER] = "wait_other_ms",
	[COL_BUILD] = "build",
};

/* What sources= calls the states, then the units */
static const char *const source_names[USAGE_STATES + USAGE_UNITS] = {
	[USAGE_PANEL] = "panel",
	[USAGE_TOUCH] = "touch",
	[USAGE_MOTION] = "motion",
	[USAGE_MOTOR] = "motor",
	[USAGE_ADVERTISING] = "advertising",
	[USAGE_CONNECTION] = "connection",
	[USAGE_SUPPLY] = "supply",
	[USAGE_STATES + USAGE_GPU_US] = "gpu",
	[USAGE_STATES + USAGE_FRAMES] = "frames",
	[USAGE_STATES + USAGE_SENT] = "sent",
	[USAGE_STATES + USAGE_RECEIVED] = "received",
	[USAGE_STATES + USAGE_FLASH_READ] = "flash_read",
	[USAGE_STATES + USAGE_FLASH_WRITTEN] = "flash_written",
	[USAGE_STATES + USAGE_FLASH_ERASED] = "flash_erased",
	[USAGE_STATES + USAGE_RAISES] = "raises",
};

static const char *const event_names[USAGE_EVENT_KINDS] = {
	[EVENT_START] = "start",   [EVENT_LIT] = "lit",	    [EVENT_FRONT] = "front",
	[EVENT_SUPPLY] = "supply", [EVENT_CLOCK] = "clock",
};

__attribute__((format(printf, 2, 3))) static void put(struct page *page, const char *format, ...)
{
	va_list args;
	int n;

	if (page->full)
		return;
	va_start(args, format);
	n = vsnprintf(page->out + page->len, page->size - page->len, format, args);
	va_end(args);
	if (n < 0 || (size_t)n >= page->size - page->len)
		page->full = true;
	else
		page->len += n;
}

/* Whether everything since mark fits; else the page ends there */
static bool fits(struct page *page, size_t mark)
{
	if (page->full) {
		page->len = mark;
		page->out[mark] = '\0';
	}
	return !page->full;
}

static void summary(struct page *page)
{
	uint32_t utc, session, hours, events, pending, sources, errors;
	struct usage_cursor stored;
	const char *join = "";
	osal_irq_state_t lock;
	int offset;

	lock = osal_irq_lock();
	utc = usage_utc(usage_settle());
	offset = usage.offset_min;
	session = usage.session;
	hours = usage.hour_end;
	events = usage.event_end;
	stored = usage.stored;
	errors = usage.errors;
	sources = usage.sources;
	osal_irq_unlock(lock);

	/* Before usage_restored() nothing waits to be stored */
	pending = usage.restored ? hours - stored.hour + events - stored.event : 0;
	put(page,
	    "version=%u session=%u utc=%u offset=%d hours=%u,%u events=%u,%u pending=%u errors=%u "
	    "sources=",
	    VERSION, session, utc, offset, usage_first(hours, CONFIG_JANUS_USAGE_HOURS), hours + 1,
	    usage_first(events, CONFIG_JANUS_USAGE_EVENTS), events, pending, errors);
	for (unsigned i = 0; i < USAGE_STATES + USAGE_UNITS; i++) {
		if (sources & 1U << i) {
			put(page, "%s%s", join, source_names[i]);
			join = "+";
		}
	}
	put(page, "%s\n", *join ? "" : "none");
}

/* Row i of the names, if there is one: the rates, the names by id, then what they overflow to */
static bool name_row(struct page *page, unsigned i)
{
	static const char *const kinds[USAGE_NAME_KINDS] = {
		[USAGE_APP] = "app", [USAGE_THREAD] = "thread", [USAGE_WAIT] = "wait",
		[USAGE_IRQ] = "irq", [USAGE_WAKE] = "wake",	[USAGE_BUILD] = "build",
	};

	if (i < USAGE_RATES) {
		if (!usage.hz[i])
			return false;
		put(page, "rate,%u,%u\n", i, usage.hz[i]);
		return true;
	}
	i -= USAGE_RATES;
	if (i < CONFIG_JANUS_USAGE_NAMES) {
		if (!usage.names[i].text[0])
			return false;
		put(page, "%s,%u,%s\n", kinds[usage.names[i].kind], i, usage_name(i));
		return true;
	}
	i -= CONFIG_JANUS_USAGE_NAMES;
	if (!usage.overflow[i] && (i != USAGE_APP || usage.fronted))
		return false;
	put(page, "%s,%u,%s\n", kinds[i], USAGE_OTHER, usage_name(USAGE_OTHER));
	return true;
}

/* The names after the first skip ones */
static int names(struct page *page, uint32_t skip)
{
	uint32_t row = 0;
	size_t start, mark;

	/* So that whoever goes on to read the threads knows them all */
	usage_walk();
	put(page, "kind,id,name\n");
	start = page->len;
	for (unsigned i = 0; i < USAGE_RATES + CONFIG_JANUS_USAGE_NAMES + USAGE_NAME_KINDS; i++) {
		mark = page->len;
		if (!name_row(page, i))
			continue;
		if (row++ < skip)
			page->len = mark;
		else if (!fits(page, mark))
			break;
	}
	page->out[page->len] = '\0';
	if (skip > row)
		return -ERANGE;
	return page->full && page->len == start ? -ENOSPC : 0;
}

/* Of the hour in slot, the row of its table with all numbers */
static int hour_row(struct page *page, uint32_t n, const struct usage_slot *slot)
{
	const struct usage_hour *hour = &slot->hour;

	put(page, "%u,%u,%d,%u", n, hour->utc, hour->offset_min, hour->flags);
	for (unsigned i = 0; i < USAGE_COLS; i++)
		put(page, ",%u", hour->v[i]);
	put(page, "\n");
	return 0;
}

/* The hour's destinations; -EAGAIN when it ended meanwhile, so that the slot is out of date */
static int app_rows(struct page *page, uint32_t n, const struct usage_slot *slot)
{
	struct usage_app row;
	int rc;

	for (unsigned i = 0; i < slot->app_count; i++) {
		rc = usage_get_app(n, slot, i, &row);
		if (rc < 0)
			return rc;
		if (rc)
			put(page, "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n", n, row.id, row.visits,
			    row.lit_ms, row.light, row.run_ms, row.kcycles, row.gpu_us, row.frames,
			    row.inputs, row.tail_ms);
	}
	return 0;
}

static int thread_rows(struct page *page, uint32_t n, const struct usage_slot *slot)
{
	struct usage_thread row;
	int rc;

	for (unsigned i = 0; i < slot->thread_count; i++) {
		rc = usage_get_thread(n, slot, i, &row);
		if (rc < 0)
			return rc;
		if (rc)
			put(page, "%u,%u,%u,%u\n", n, row.id, row.kcycles, row.dark_kcycles);
	}
	return 0;
}

static int waker_rows(struct page *page, uint32_t n, const struct usage_slot *slot)
{
	struct usage_waker row;
	int rc;

	for (unsigned i = 0; i < slot->waker_count; i++) {
		rc = usage_get_waker(n, slot, i, &row);
		if (rc < 0)
			return rc;
		if (rc)
			put(page, "%u,%u,%u,%u\n", n, row.id, row.deep, row.idle);
	}
	return 0;
}

/* The rows of the hours from n on, those of one hour together */
static int hours(struct page *page, uint32_t n,
		 int (*rows)(struct page *page, uint32_t n, const struct usage_slot *slot))
{
	struct usage_slot slot;
	uint32_t end = usage.hour_end;
	size_t start = page->len, mark;
	int rc;

	if (n < usage_first(end, CONFIG_JANUS_USAGE_HOURS) || n > end + 1)
		return -ERANGE;
	while (!page->full && n <= usage.hour_end) {
		/* Overwritten while the page was made: what is on it already still stands */
		if (!usage_get_hour(n, &slot))
			return page->len == start ? -ERANGE : 0;
		mark = page->len;
		rc = rows(page, n, &slot);
		if (rc < 0) {
			/* It is read again when it just ended; one that lost rows has none */
			page->len = mark;
			page->out[mark] = '\0';
			page->full = false;
			n += rc != -EAGAIN;
		} else if (fits(page, mark)) {
			n++;
		}
	}
	return page->full && page->len == start ? -ENOSPC : 0;
}

static int events(struct page *page, uint32_t n)
{
	struct usage_event event;
	uint32_t detail, end, tail;
	size_t start, mark;
	int32_t extra;

	if (n < usage_first(usage.event_end, CONFIG_JANUS_USAGE_EVENTS) || n > usage.event_end)
		return -ERANGE;
	put(page, "seq,utc,ms,kind,detail,extra,end,tail_ms\n");
	start = page->len;
	for (; !page->full && usage_get_event(n, &event); n++) {
		mark = page->len;
		detail = event.detail;
		extra = event.extra;
		end = tail = 0;
		if (event.kind == EVENT_LIT) {
			detail = LIT_SOURCE(event.detail);
			extra = LIT_INPUTS(event.detail);
			end = LIT_END(event.detail);
			tail = event.extra;
		}
		put(page, "%u,%u,%u,%s,%u,%d,%u,%u\n", n, event.utc, event.ms,
		    event_names[event.kind], detail, extra, end, tail);
		fits(page, mark);
	}
	return page->full && page->len == start ? -ENOSPC : 0;
}

static int hour_table(struct page *page, uint32_t n)
{
	put(page, "seq,utc,offset_min,flags");
	for (unsigned i = 0; i < USAGE_COLS; i++)
		put(page, ",%s", col_names[i]);
	put(page, "\n");
	return hours(page, n, hour_row);
}

static int app_table(struct page *page, uint32_t n)
{
	put(page, "hour,app,visits,lit_ms,light,run_ms,kcycles,gpu_us,frames,inputs,tail_ms\n");
	return hours(page, n, app_rows);
}

static int thread_table(struct page *page, uint32_t n)
{
	usage_walk();
	put(page, "hour,thread,kcycles,dark_kcycles\n");
	return hours(page, n, thread_rows);
}

static int waker_table(struct page *page, uint32_t n)
{
	put(page, "hour,source,deep,idle\n");
	return hours(page, n, waker_rows);
}

/* A decimal number and nothing else */
static bool parse(const char *text, uint32_t *n)
{
	unsigned digit;

	if (!*text)
		return false;
	for (*n = 0; *text; text++) {
		digit = *text - '0';
		if (digit > 9 || *n > (UINT32_MAX - digit) / 10)
			return false;
		*n = *n * 10 + digit;
	}
	return true;
}

int usage_report(const char *line, char *out, size_t size)
{
	static const struct {
		const char *name;
		int (*table)(struct page *page, uint32_t n);
	} tables[] = {
		{ "usage names ", names },	 { "usage hours ", hour_table },
		{ "usage apps ", app_table },	 { "usage threads ", thread_table },
		{ "usage wakes ", waker_table }, { "usage events ", events },
	};
	struct page page = { .out = out, .size = size };
	uint32_t n = 0;
	int rc = -EINVAL;

	if (!size)
		return -ENOSPC;
	out[0] = '\0';
	if (!strcmp(line, "usage")) {
		summary(&page);
		rc = page.full ? -ENOSPC : 0;
	} else if (!strcmp(line, "usage names")) {
		rc = names(&page, 0);
	}
	for (size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++) {
		size_t len = strlen(tables[i].name);

		if (!strncmp(line, tables[i].name, len) && parse(line + len, &n))
			rc = tables[i].table(&page, n);
	}
	return rc ? rc : (int)page.len;
}
#endif
