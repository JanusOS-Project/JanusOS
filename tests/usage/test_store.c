// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The diary's rings once they are full, and its records: stored, and back in another session.
 */
#include "harness.h"

#include <stdarg.h>
#include <stdio.h>

static uint8_t store[6000];
static size_t stored;

/* What is finished, with names and rates in place of this session's ids */
struct text {
	char text[5000];
	size_t len;
};

static struct text before, after;

static void add(struct text *t, const char *format, ...) __attribute__((format(printf, 2, 3)));

static void add(struct text *t, const char *format, ...)
{
	va_list args;

	va_start(args, format);
	t->len += vsnprintf(t->text + t->len, sizeof(t->text) - t->len, format, args);
	va_end(args);
	if (t->len >= sizeof(t->text)) {
		CHECK(!"room for the text");
		t->len = 0;
	}
}

static uint32_t run_at(const struct usage_hour *hour, uint32_t hz)
{
	for (unsigned i = 0; i < USAGE_RATES; i++) {
		if (usage.hz[i] == hz)
			return hour->v[COL_RUN_MS + i];
	}
	return 0;
}

static void finished(struct text *t, uint32_t first_hour, uint32_t first_event)
{
	struct usage_slot slot;
	struct usage_event event;
	struct usage_app app;
	struct usage_thread thread;
	struct usage_waker waker;

	t->len = 0;
	for (uint32_t n = first_event; usage_get_event(n, &event); n++)
		add(t, "%u %u %u %s %d\n", event.kind, event.utc, event.ms,
		    event.kind == EVENT_FRONT ? usage_name(event.detail) : "", event.extra);
	for (uint32_t n = first_hour; n < usage.hour_end && usage_get_hour(n, &slot); n++) {
		add(t, "%u %d %u:", slot.hour.utc, slot.hour.offset_min, slot.hour.flags);
		for (unsigned i = 0; i < USAGE_COLS; i++) {
			if (i != COL_BUILD && (i < COL_RUN_MS || i >= COL_RUN_MS + USAGE_RATES))
				add(t, " %u", slot.hour.v[i]);
		}
		add(t, " run %u %u, %s\n", run_at(&slot.hour, 100000000),
		    run_at(&slot.hour, 48000000), usage_name(slot.hour.v[COL_BUILD]));
		for (unsigned i = 0; i < slot.app_count; i++) {
			CHECK_EQ(usage_get_app(n, &slot, i, &app), 1);
			add(t, "%s %u %u %u %u %u %u %u %u %u\n", usage_name(app.id), app.visits,
			    app.lit_ms, app.light, app.run_ms, app.kcycles, app.gpu_us, app.frames,
			    app.inputs, app.tail_ms);
		}
		for (unsigned i = 0; i < slot.thread_count; i++) {
			CHECK_EQ(usage_get_thread(n, &slot, i, &thread), 1);
			add(t, "%s %u %u\n", usage_name(thread.id), thread.kcycles,
			    thread.dark_kcycles);
		}
		for (unsigned i = 0; i < slot.waker_count; i++) {
			CHECK_EQ(usage_get_waker(n, &slot, i, &waker), 1);
			add(t, "%u %s %u %u\n",
			    waker.id < USAGE_OTHER ? usage.names[waker.id].kind : USAGE_WAKE,
			    usage_name(waker.id), waker.deep, waker.idle);
		}
	}
}

/* As the usage service does it, with a buffer of size */
static void store_all(size_t size)
{
	size_t len;

	while (stored + size <= sizeof(store) && (len = usage_export(store + stored, size))) {
		CHECK(len <= size);
		stored += len;
		usage_stored();
	}
	CHECK_EQ(usage_export(store, size), 0);
}

static void live_an_hour(unsigned seed)
{
	static const char *const apps[] = { "face", "launcher", "settings", "hello" };

	usage_set(USAGE_MOTION, 1);
	usage_wake(seed % PMON_SOURCES);
	usage_set(USAGE_PANEL, 60);
	for (unsigned i = 0; i < 3; i++) {
		usage_front(apps[(seed + i) % 4]);
		pass(1000 + seed * 10);
		usage_idle(i % 2, 300000);
		usage_rate(i % 2 ? 48000000 : 100000000);
		usage_add(USAGE_GPU_US, 70 + seed);
	}
	usage_input();
	usage_ended(USAGE_END_TIMEOUT);
	usage_set(USAGE_PANEL, 0);
	usage_deadline(threads[1].name, 0);
	usage_woken(USAGE_BY_DEADLINE, NULL);
	usage_idle(true, 2000);
	usage_woken(USAGE_BY_DEVICE, "rtc@0");
	usage_idle(seed % 2, 2000);
	threads[1].cycles += 7000000 + seed * 1000;
	threads[2].cycles += 3000000;
	pass(60000 - 3 * (1000 + seed * 10));
	tell_clock();
	minutes(59);
}

static void live(unsigned count)
{
	fresh(TEN, true);
	usage_build("0.0.1-abcdef0");
	set_thread(0, "idle", 0);
	set_thread(1, "gui", 0);
	set_thread(2, "a longer thread's name", 0);
	usage_battery(3987, 66);
	tell_clock();
	for (unsigned i = 0; i < count; i++)
		live_an_hour(i);
}

static void round_trip(void)
{
	size_t first;

	live(3);
	finished(&before, 0, 0);
	ask("usage");
	/*
	 * Three hours, a start, and each hour a stretch lit with three destinations, before which
	 * the last hour's came back into view
	 */
	CHECK_STR(value("pending="), "18");
	CHECK_STR(value("errors="), "0");

	/* The same again until it is stored */
	stored = 0;
	first = usage_export(store, USAGE_RECORD_MAX);
	CHECK(first > 0 && first <= USAGE_RECORD_MAX);
	CHECK_EQ(usage_export(store, USAGE_RECORD_MAX), first);
	usage_failed();
	ask("usage");
	CHECK_STR(value("pending="), "18");
	CHECK_STR(value("errors="), "1");
	CHECK_EQ(usage_export(store, USAGE_RECORD_MAX - 1), 0);
	store_all(USAGE_RECORD_MAX);
	ask("usage");
	CHECK_STR(value("pending="), "0");

	/* In another session, which knows other names and starts at another rate */
	fresh(TEN + 10 * HOUR, false);
	usage.hz[0] = 48000000;
	usage_front("hello");
	usage_set(USAGE_SUPPLY, 1);
	tell_clock();
	CHECK_EQ(usage_import(store, stored), stored);
	finished(&after, 0, 0);
	CHECK_STR(after.text, before.text);
	usage_restored();
	/* Then what was kept aside: the start and the supply. Only that is left to store. */
	CHECK_EQ(usage.event_end, 17);
	ask("usage events 15");
	CHECK_STR(cell_text(0, "kind"), "start");
	CHECK_EQ(cell(0, "utc"), TEN + 10 * HOUR);
	CHECK_STR(cell_text(1, "kind"), "supply");
	ask("usage");
	CHECK_STR(value("pending="), "2");
	/* Too late for more */
	CHECK_EQ(usage_import(store, stored), 0);

	/* The next hour comes after the others, in the report as in the store */
	live_an_hour(4);
	ask("usage hours 3");
	CHECK_EQ(cell(0, "utc"), TEN + 10 * HOUR);
	store_all(3 * USAGE_RECORD_MAX);
	finished(&before, 0, 0);
	fresh(TEN + 20 * HOUR, false);
	CHECK_EQ(usage_import(store, stored), stored);
	finished(&after, 0, 0);
	CHECK_STR(after.text, before.text);
}

static size_t record_len(size_t at)
{
	uint16_t len;

	memcpy(&len, store + at + 2, sizeof(len));
	return len;
}

static void damaged(void)
{
	size_t second, third;

	live(2);
	stored = 0;
	store_all(USAGE_RECORD_MAX);
	second = record_len(0);
	third = second + record_len(second);

	/* Cut in the middle of a record, and before its head is whole */
	fresh(TEN, false);
	CHECK_EQ(usage_import(store, third - 1), second);
	CHECK_EQ(usage_import(store + second, 3), 0);
	/* It goes on where it stopped */
	CHECK_EQ(usage_import(store + second, stored - second), stored - second);
	CHECK_EQ(usage.hour_end, 2);

	/* Of another version, or none */
	fresh(TEN, false);
	store[second + 1]++;
	CHECK_EQ(usage_import(store, stored), second);
	CHECK_EQ(usage.event_end, 1);
	store[second + 1]--;
	store[second] = 0x7F;
	CHECK_EQ(usage_import(store, stored), second);
	memset(store, 0, sizeof(store));
	CHECK_EQ(usage_import(store, stored), 0);
	memset(store, 0xFF, sizeof(store));
	CHECK_EQ(usage_import(store, stored), 0);
	CHECK_EQ(usage_import(store, 0), 0);

	/* Rows without their hour are dropped */
	live(1);
	stored = 0;
	store_all(USAGE_RECORD_MAX);
	fresh(TEN, false);
	for (size_t at = 0; at < stored; at += record_len(at)) {
		if (store[at] != 1)
			CHECK_EQ(usage_import(store + at, record_len(at)), record_len(at));
	}
	CHECK_EQ(usage.hour_end, 0);
	CHECK_EQ(usage.app_end, 0);
	CHECK_EQ(usage.thread_end, 0);
	CHECK_EQ(usage.waker_end, 0);
	CHECK_EQ(usage.event_end, 5);
}

static void overflow(void)
{
	const unsigned hours = CONFIG_JANUS_USAGE_HOURS + 3;
	const unsigned visits = CONFIG_JANUS_USAGE_ROWS / CONFIG_JANUS_USAGE_HOURS + 1;
	uint32_t first;

	/* The oldest hours go; a number that is gone says so */
	live(hours);
	first = hours - CONFIG_JANUS_USAGE_HOURS;
	ask("usage");
	CHECK_EQ(usage.hour_end, hours);
	snprintf(before.text, sizeof(before.text), "%u,%u", first, hours + 1);
	CHECK_STR(value("hours="), before.text);
	CHECK_STR(ask("usage hours %u", first - 1), "error -34");
	CHECK_STR(ask("usage apps %u", first - 1), "error -34");
	ask("usage hours %u", first);
	CHECK_EQ(cell(0, "seq"), first);
	CHECK_EQ(cell(0, "utc"), TEN + first * HOUR);

	/* So do events */
	while (usage.event_end <= CONFIG_JANUS_USAGE_EVENTS + 5)
		usage_set(USAGE_SUPPLY, !usage.level[USAGE_SUPPLY]);
	first = usage.event_end - CONFIG_JANUS_USAGE_EVENTS;
	CHECK_STR(ask("usage events %u", first - 1), "error -34");
	ask("usage events %u", first);
	CHECK_EQ(cell(0, "seq"), first);

	/* Only what is left is stored */
	finished(&before, usage.hour_end - 2, usage.event_end - 5);
	usage.stored.hour = usage.exported.hour = usage.hour_end - 2;
	usage.stored.event = usage.exported.event = 0;
	stored = 0;
	while (usage_export(store, USAGE_RECORD_MAX)) {
		usage_stored();
		stored++;
	}
	CHECK(stored >= CONFIG_JANUS_USAGE_EVENTS + 2 && stored <= CONFIG_JANUS_USAGE_EVENTS + 10);

	/* An hour whose rows were overwritten is there without them */
	fresh(TEN, true);
	tell_clock();
	for (unsigned h = 0; h < CONFIG_JANUS_USAGE_HOURS; h++) {
		usage_set(USAGE_PANEL, 100);
		usage_front("face");
		pass(100);
		usage_front("launcher");
		pass(100);
		usage_front("hello");
		pass(100);
		usage_set(USAGE_PANEL, 0);
		for (unsigned i = 0; i < visits; i++) {
			char name[8];

			/* As many destinations as the names allow */
			snprintf(name, sizeof(name), "x%u", i % (CONFIG_JANUS_USAGE_NAMES - 3));
			usage_front(name);
			usage_set(USAGE_PANEL, 100);
			pass(10);
			usage_set(USAGE_PANEL, 0);
		}
		minutes(60);
	}
	CHECK(usage.app_end > CONFIG_JANUS_USAGE_ROWS);
	ask("usage apps 0");
	CHECK(cell(0, "hour") > 0);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "seq"), 0);
	while (usage_export(store, USAGE_RECORD_MAX))
		usage_stored();
	ask("usage");
	CHECK_STR(value("pending="), "0");
}

void test_store(void)
{
	round_trip();
	damaged();
	overflow();
}
