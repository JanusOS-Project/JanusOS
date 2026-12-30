// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder of the user interface's stages. Any context may record, so the totals and the ring
 * of samples change with interrupts locked; the input that awaits its frame is the gui thread's
 * alone.
 */
#include "trace/ui.h"

#ifdef CONFIG_JANUS_GUI_PROFILE
#include "osal/osal.h"
#include <string.h>

#define SAMPLES 256U

static const char *const names[UI_STAGES] = {
	"io",	      "xml",	    "create",	    "layout",	 "snapshot",	  "scale",
	"render",     "flush",	    "wait",	    "lcd",	 "present",	  "input",
	"cache_hit",  "cache_miss", "epic_submit",  "epic_wait", "epic_copy",	  "epic_done",
	"epic_retry", "epic_skip",  "compose",	    "te",	 "te_wait",	  "bus",
	"dispatch",   "defer",	    "slip",	    "worker_io", "input_present", "capture_band",
	"response",   "job_wait",   "prepare_wait", "prepare",	 "resolve"
};
#define GAPS 128
/* The answers kept for their median, a pause between two movements, and how long an input may
 * wait for the motion it asked for, in us */
#define ANSWERS	  32
#define PAUSE_US  100000U
#define ANSWER_US 2000000U
/* The panel's scan, taken from its tearing effect line; the refresh period without one */
#define SCAN_MIN_US 8000U
#define SCAN_MAX_US 30000U
#ifdef CONFIG_LV_DEF_REFR_PERIOD
#define SCAN_US (CONFIG_LV_DEF_REFR_PERIOD * 1000U)
#else
#define SCAN_US 16667U
#endif
struct cadence {
	uint32_t gaps[GAPS], last;
};
static struct cadence displayed, started;
static struct ui_total totals[UI_STAGES];
static struct ui_sample ring[SAMPLES];
static uint32_t next, valid;
static uint32_t (*clock_ticks)(void), (*microseconds)(uint32_t);
static uint32_t first_point, queued_ms;
static bool pending;
/* The input that asked last, the gui thread's alone, and whether its motion has started */
static uint32_t asked_at, asked_ms;
static bool asked, answered;
static uint32_t answers[ANSWERS];
static uint32_t scan_us = SCAN_US;

void ui_trace_init(uint32_t (*cycles)(void), uint32_t (*to_us)(uint32_t))
{
	microseconds = to_us;
	clock_ticks = to_us ? cycles : NULL;
	ui_trace_reset();
}

void ui_trace_reset(void)
{
	osal_irq_state_t key = osal_irq_lock();

	valid = 0;
	memset(totals, 0, sizeof(totals));
	pending = false;
	asked = false;
	answered = false;
	osal_irq_unlock(key);
}

const char *ui_trace_name(enum ui_stage stage)
{
	return (unsigned)stage < UI_STAGES ? names[stage] : NULL;
}

uint32_t ui_trace_begin(void)
{
	return clock_ticks ? clock_ticks() : 0;
}

static void append(enum ui_stage stage, uint32_t now, uint32_t us, uint32_t value)
{
	struct ui_total *total;
	osal_irq_state_t key;

	if ((unsigned)stage >= UI_STAGES)
		return;
	key = osal_irq_lock();
	total = &totals[stage];
	if (stage == UI_PRESENT || stage == UI_TE_WAIT) {
		struct cadence *c = stage == UI_PRESENT ? &displayed : &started;
		if (total->count)
			c->gaps[(total->count - 1) % GAPS] = microseconds(now - c->last);
		c->last = now;
	}
	if (stage == UI_TE && us >= SCAN_MIN_US && us <= SCAN_MAX_US)
		scan_us = us;
	if (stage == UI_RESPONSE)
		answers[total->count % ANSWERS] = us;
	total->count++;
	total->us += us;
	total->value += value;
	if (us > total->worst)
		total->worst = us;
	ring[next % SAMPLES] = (struct ui_sample){ next, now, us, value, stage };
	next++;
	if (valid < SAMPLES)
		valid++;
	osal_irq_unlock(key);
}

void ui_trace_record(enum ui_stage stage, uint32_t us, uint32_t value)
{
	if (clock_ticks)
		append(stage, clock_ticks(), us, value);
}

void ui_trace_end(enum ui_stage stage, uint32_t start, uint32_t value)
{
	if (clock_ticks) {
		uint32_t now = clock_ticks();

		append(stage, now, microseconds(now - start), value);
	}
}

struct ui_total ui_trace_total(enum ui_stage stage)
{
	osal_irq_state_t key = osal_irq_lock();
	struct ui_total t = { 0 };

	if ((unsigned)stage < UI_STAGES)
		t = totals[stage];
	osal_irq_unlock(key);
	return t;
}

static unsigned intervals(struct cadence *c, enum ui_stage stage, uint32_t *samples,
			  unsigned capacity)
{
	osal_irq_state_t key = osal_irq_lock();
	unsigned end = totals[stage].count;
	unsigned n;
	if (end)
		end--;
	n = end < GAPS ? end : GAPS;
	if (n > capacity)
		n = capacity;
	for (unsigned i = 0; i < n; i++)
		samples[i] = c->gaps[(end - n + i) % GAPS];
	osal_irq_unlock(key);
	return n;
}

unsigned ui_trace_present_gaps(uint32_t *samples, unsigned capacity)
{
	return intervals(&displayed, UI_PRESENT, samples, capacity);
}

unsigned ui_trace_scan_gaps(uint32_t *samples, unsigned capacity)
{
	return intervals(&started, UI_TE_WAIT, samples, capacity);
}

uint32_t ui_trace_next(void)
{
	osal_irq_state_t key = osal_irq_lock();
	uint32_t n = next;

	osal_irq_unlock(key);
	return n;
}

bool ui_trace_read(uint32_t sequence, struct ui_sample *sample)
{
	osal_irq_state_t key = osal_irq_lock();
	bool found = sample && next - sequence - 1 < valid;

	if (found)
		*sample = ring[sequence % SAMPLES];
	osal_irq_unlock(key);
	return found;
}

/* The GUI thread alone owns the pending input. */
void ui_trace_input(uint32_t age_ms)
{
	if (!pending && clock_ticks) {
		first_point = clock_ticks();
		queued_ms = age_ms;
		pending = true;
	}
}

/* The GUI thread alone owns what asked, too. */
void ui_trace_ask(uint32_t age_ms)
{
	if (!clock_ticks)
		return;
	asked_at = clock_ticks();
	asked_ms = age_ms;
	asked = true;
}

void ui_trace_motion(void)
{
	if (!asked || !clock_ticks)
		return;
	asked = false;
	answered = asked_ms * 1000U + microseconds(clock_ticks() - asked_at) < ANSWER_US;
}

struct ui_input_stamp ui_trace_stamp(bool last)
{
	struct ui_input_stamp stamp = {
		first_point, queued_ms, asked_at, asked_ms, pending, last && answered,
	};

	if (last)
		answered = false;
	return stamp;
}

void ui_trace_presented(struct ui_input_stamp stamp)
{
	uint32_t now;

	if (!clock_ticks)
		return;
	now = clock_ticks();
	if (stamp.valid)
		ui_trace_record(UI_INPUT_PRESENT,
				stamp.queued * 1000U + microseconds(now - stamp.tick), 1);
	if (stamp.answers)
		ui_trace_record(UI_RESPONSE,
				stamp.asked_age * 1000U + microseconds(now - stamp.asked), 1);
}

/* In place, ascending: at most GAPS values, off the paths that are measured */
static void sort(uint32_t *v, unsigned n)
{
	for (unsigned i = 1; i < n; i++) {
		uint32_t x = v[i];
		unsigned k = i;

		for (; k && v[k - 1] > x; k--)
			v[k] = v[k - 1];
		v[k] = x;
	}
}

static uint32_t rank(const uint32_t *v, unsigned n, unsigned percent)
{
	return n ? v[(n * percent - 1) / 100] : 0;
}

void ui_trace_pace(struct ui_pace *out)
{
	uint32_t v[GAPS];
	unsigned n = ui_trace_present_gaps(v, GAPS), kept = 0;
	struct ui_total total = ui_trace_total(UI_RESPONSE);
	osal_irq_state_t key;

	*out = (struct ui_pace){ .scan = scan_us, .answers = total.count };
	for (unsigned i = 0; i < n; i++) {
		unsigned scans = (v[i] + out->scan / 2) / out->scan;

		if (v[i] > PAUSE_US)
			continue;
		out->skipped += scans > 1 ? scans - 1 : 0;
		v[kept++] = v[i];
	}
	sort(v, kept);
	out->gaps = kept;
	out->median = rank(v, kept, 50);
	out->p95 = rank(v, kept, 95);
	out->longest = kept ? v[kept - 1] : 0;
	n = total.count < ANSWERS ? total.count : ANSWERS;
	key = osal_irq_lock();
	memcpy(v, answers, n * sizeof(*v));
	osal_irq_unlock(key);
	sort(v, n);
	out->answer_median = rank(v, n, 50);
	out->answer_p95 = rank(v, n, 95);
	out->answer_longest = total.worst;
}

bool ui_trace_consume(uint32_t *age_us)
{
	if (!pending)
		return false;
	pending = false;
	*age_us = queued_ms * 1000U + microseconds(clock_ticks() - first_point);
	return true;
}
#endif
