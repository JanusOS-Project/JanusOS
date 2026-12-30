// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the diary counts, to which hour, destination and thread, and when an hour ends.
 */
#include "harness.h"
#include "trace/idle.h"

/* The recorder's calls are the diary's sources too. First, as the recorder starts only once. */
static void recorder(void)
{
	static const struct pmon_reading reading = { .mv = 3900,
						     .pct = 70,
						     .quality = PMON_VOLTAGE };
	static const struct pmon_reading invalid = { .mv = 1, .pct = 1 };

	memset(&usage, 0, sizeof(usage));
	up = 0;
	boot_utc = TEN;
	pmon_begin(9, 0x30, true);
	usage_restored();
	tell_clock();
	pmon_sample(&reading);
	pmon_sample(&invalid);
	pmon_sample(NULL);

	usage_set(USAGE_PANEL, 100);
	pass(1000);
	pmon_dark();
	pass(1000);
	pmon_press(PMON_LOWER);
	pmon_visible();
	usage_set(USAGE_PANEL, 100);
	pass(1000);
	pmon_dark();
	pass(3000);
	pmon_residency(PMON_IDLE, 2000000, 0);
	pmon_residency(PMON_DEEP, 1000000, 0);
	pmon_press(PMON_WRIST);
	pmon_visible();
	usage_set(USAGE_PANEL, 100);

	pmon_rate(48000000, true);
	pass(500);
	pmon_link(true, false);
	pmon_interval(15000, 0, 400);
	pass(100);
	pmon_interval(60000, 4, 400);
	pass(200);
	pmon_link(false, false);
	pmon_packet(true, true);
	pmon_packet(true, false);
	pmon_packet(false, true);
	pmon_motion_batch(12, false, 1000);
	pass(50);
	pmon_motion_armed(true);
	pass(50);
	pmon_motion_armed(false);
	pass(25);
	pmon_motion_batch(-EIO, false, 1000);
	pass(50);
	pmon_gesture(PMON_RAISED, 0);
	pmon_gesture(PMON_LOWERED, 0);

	ask("usage hours 0");
	CHECK_EQ(cell(0, "mv0"), 3900);
	CHECK_EQ(cell(0, "mv1"), 3900);
	CHECK_EQ(cell(0, "pct1"), 70);
	CHECK_EQ(cell(0, "lit_ms"), 1000 + 1000 + 975);
	CHECK_EQ(cell(0, "wake_other"), 1);
	CHECK_EQ(cell(0, "wake_lower"), 1);
	CHECK_EQ(cell(0, "wake_wrist"), 1);
	CHECK_EQ(cell(0, "idle_ms"), 2000);
	CHECK_EQ(cell(0, "deep_ms"), 1000);
	CHECK_EQ(cell(0, "deep_n"), 1);
	CHECK_EQ(cell(0, "run0_ms"), 3000);
	CHECK_EQ(cell(0, "run1_ms"), 975);
	CHECK_EQ(cell(0, "conn_fast_ms"), 100);
	CHECK_EQ(cell(0, "conn_idle_ms"), 200);
	CHECK_EQ(cell(0, "sent"), 1);
	CHECK_EQ(cell(0, "received"), 1);
	CHECK_EQ(cell(0, "motion_ms"), 75);
	CHECK_EQ(cell(0, "raises"), 1);
	ask("usage events 0");
	CHECK_STR(cell_text(0, "kind"), "start");
	CHECK_EQ(cell(0, "detail"), 0x30);
	CHECK_EQ(cell(0, "extra"), 9);
	ask("usage names");
	CHECK_STR(cell_text(0, "name"), "100000000");
	CHECK_STR(cell_text(1, "name"), "48000000");
}

/* Each state's time and each unit in its own column, and nowhere else */
static void columns(void)
{
	static const struct {
		enum usage_state what;
		unsigned level;
		const char *column;
	} states[] = {
		{ USAGE_TOUCH, 1, "touch_ms" },		 { USAGE_MOTION, 1, "motion_ms" },
		{ USAGE_MOTOR, 1, "motor_ms" },		 { USAGE_ADVERTISING, 1, "adv_slow_ms" },
		{ USAGE_ADVERTISING, 2, "adv_fast_ms" }, { USAGE_CONNECTION, 1, "conn_idle_ms" },
		{ USAGE_CONNECTION, 2, "conn_fast_ms" }, { USAGE_SUPPLY, 1, "supply_ms" },
	};
	static const char *const units[USAGE_UNITS] = {
		[USAGE_GPU_US] = "gpu_us",
		[USAGE_FRAMES] = "frames",
		[USAGE_SENT] = "sent",
		[USAGE_RECEIVED] = "received",
		[USAGE_FLASH_READ] = "flash_read",
		[USAGE_FLASH_WRITTEN] = "flash_written",
		[USAGE_FLASH_ERASED] = "flash_erased",
		[USAGE_RAISES] = "raises",
	};

	fresh(TEN, true);
	tell_clock();
	for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {
		usage_set(states[i].what, states[i].level);
		pass(i + 1);
		/* Told again it goes on */
		usage_set(states[i].what, states[i].level);
		pass(100);
		usage_set(states[i].what, 0);
		pass(10);
	}
	usage_set(USAGE_STATES, 1);
	for (unsigned i = 0; i < USAGE_UNITS; i++)
		usage_add(i, i + 1);
	usage_add(USAGE_UNITS, 1);
	ask("usage hours 0");
	for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++)
		CHECK_EQ(cell(0, states[i].column), 101 + i);
	for (unsigned i = 0; i < USAGE_UNITS; i++)
		CHECK_EQ(cell(0, units[i]), i + 1);
	CHECK_EQ(cell(0, "lit_ms"), 0);
	CHECK_EQ(cell(0, "run0_ms"), up);
	CHECK_EQ(cell(0, "span_ms"), up);
}

static void hours(void)
{
	/* A minute and a second before eleven */
	fresh(TEN + HOUR - 61, true);
	pass(1000);
	tell_clock();
	usage_battery(4000, 90);
	usage_set(USAGE_MOTION, 1);
	pass(30000);
	usage_battery(3990, 89);
	pass(30000);
	ask("usage hours 0");
	CHECK_EQ(rows(), 1);
	CHECK_EQ(cell(0, "flags"), USAGE_LATE | USAGE_OPEN);

	/* It ends with the first minute of the next, and the counting goes on there */
	tell_clock();
	ask("usage hours 0");
	CHECK_EQ(rows(), 2);
	CHECK_EQ(cell(0, "seq"), 0);
	CHECK_EQ(cell(0, "utc"), TEN + HOUR - 61);
	CHECK_EQ(cell(0, "flags"), USAGE_LATE);
	CHECK_EQ(cell(0, "span_ms"), 61000);
	CHECK_EQ(cell(0, "motion_ms"), 60000);
	CHECK_EQ(cell(0, "mv0"), 4000);
	CHECK_EQ(cell(0, "mv1"), 3990);
	CHECK_EQ(cell(0, "pct0"), 90);
	CHECK_EQ(cell(0, "pct1"), 89);
	CHECK_EQ(cell(1, "utc"), TEN + HOUR);
	CHECK_EQ(cell(1, "flags"), USAGE_OPEN);
	CHECK_EQ(cell(1, "span_ms"), 0);
	/* Without a reading of its own it has the last one */
	CHECK_EQ(cell(1, "mv0"), 3990);
	CHECK_EQ(cell(1, "pct1"), 89);

	minutes(59);
	ask("usage");
	CHECK_STR(value("hours="), "0,2");
	minutes(1);
	ask("usage hours 1");
	CHECK_EQ(rows(), 2);
	CHECK_EQ(cell(0, "flags"), 0);
	CHECK_EQ(cell(0, "span_ms"), HOUR * 1000);
	CHECK_EQ(cell(0, "motion_ms"), HOUR * 1000);
	CHECK_EQ(cell(0, "run0_ms"), HOUR * 1000);

	/* A minute told late ends the hour late. What it says of the clock still holds. */
	minutes(59);
	pass(65000);
	usage_clock(TEN + 3 * HOUR, 0, (uint32_t)up - 5000);
	ask("usage hours 2");
	CHECK_EQ(cell(0, "span_ms"), HOUR * 1000 + 5000);
	CHECK_EQ(cell(1, "utc"), TEN + 3 * HOUR + 5);
	CHECK_EQ(cell(1, "flags"), USAGE_LATE | USAGE_OPEN);

	/* A zone's hour, not UTC's */
	fresh(TEN + HOUR / 2 - 60, true);
	zone_min = 330;
	tell_clock();
	minutes(1);
	ask("usage hours 0");
	CHECK_EQ(rows(), 2);
	CHECK_EQ(cell(1, "utc"), TEN + HOUR / 2);
	CHECK_EQ(cell(1, "offset_min"), 330);
	CHECK_EQ(cell(1, "flags"), USAGE_OPEN);
}

static void parts(void)
{
	/* The clock's drift moves nothing */
	fresh(TEN, true);
	tell_clock();
	usage_battery(4000, 90);
	minutes(1);
	boot_utc += 2;
	minutes(1);
	boot_utc -= 2;
	minutes(1);
	ask("usage");
	CHECK_STR(value("hours="), "0,1");
	CHECK_STR(value("events="), "0,1");

	/* Set forward, then back by more than an hour */
	boot_utc += 1200;
	tell_clock();
	minutes(1);
	boot_utc -= 7200;
	tell_clock();
	ask("usage events 1");
	CHECK_EQ(rows(), 2);
	CHECK_STR(cell_text(0, "kind"), "clock");
	CHECK_EQ(cell(0, "utc"), TEN + 180 + 1200);
	CHECK_EQ(cell(0, "extra"), 1200);
	CHECK_EQ(cell(1, "extra"), -7200);
	ask("usage hours 0");
	CHECK_EQ(rows(), 3);
	CHECK_EQ(cell(0, "utc"), TEN);
	CHECK_EQ(cell(0, "flags"), USAGE_EARLY);
	CHECK_EQ(cell(0, "span_ms"), 180000);
	CHECK_EQ(cell(1, "utc"), TEN + 180 + 1200);
	CHECK_EQ(cell(1, "flags"), USAGE_LATE | USAGE_EARLY);
	CHECK_EQ(cell(1, "span_ms"), 60000);
	CHECK_EQ(cell(2, "utc"), TEN + 240 + 1200 - 7200);
	CHECK_EQ(cell(2, "flags"), USAGE_LATE | USAGE_OPEN);

	/* Another zone, and a restart */
	fresh(TEN, true);
	tell_clock();
	minutes(1);
	zone_min = 60;
	tell_clock();
	usage_set(USAGE_PANEL, 100);
	pass(30000);
	usage_close();
	pass(1000);
	ask("usage hours 0");
	CHECK_EQ(rows(), 3);
	CHECK_EQ(cell(0, "offset_min"), 0);
	CHECK_EQ(cell(0, "flags"), USAGE_EARLY);
	CHECK_EQ(cell(1, "offset_min"), 60);
	CHECK_EQ(cell(1, "flags"), USAGE_LATE | USAGE_EARLY);
	CHECK_EQ(cell(1, "lit_ms"), 30000);
	/* The watch did not restart after all: the panel is still lit, without another wake */
	CHECK_EQ(cell(2, "lit_ms"), 1000);
	CHECK_EQ(cell(2, "wake_other"), 0);
	ask("usage events 1");
	CHECK_EQ(rows(), 2);
	CHECK_STR(cell_text(0, "kind"), "front");
	CHECK_STR(cell_text(1, "kind"), "lit");
	CHECK_EQ(cell(1, "ms"), 30000);
}

/* What happens before the clock is known or the earlier sessions are back waits */
static void aside(void)
{
	fresh(TEN + 600, false);
	usage_set(USAGE_PANEL, 100);
	pass(2000);
	usage_set(USAGE_PANEL, 0);
	/* No hour ends, whatever the clock says */
	tell_clock();
	minutes(60);
	boot_utc += 100;
	tell_clock();
	usage_close();
	ask("usage");
	CHECK_STR(value("hours="), "0,1");
	CHECK_STR(value("events="), "0,0");
	usage_restored();
	ask("usage events 0");
	CHECK_EQ(rows(), 4);
	CHECK_STR(cell_text(0, "kind"), "start");
	CHECK_EQ(cell(0, "utc"), TEN + 700);
	CHECK_STR(cell_text(2, "kind"), "lit");
	CHECK_EQ(cell(2, "utc"), TEN + 700);
	CHECK_STR(cell_text(3, "kind"), "clock");
	CHECK_EQ(cell(3, "extra"), 100);
	/* The first part starts by the clock as it is known now */
	minutes(1);
	ask("usage hours 0");
	CHECK_EQ(rows(), 2);
	CHECK_EQ(cell(0, "utc"), TEN + 700);
	CHECK_EQ(cell(0, "flags"), USAGE_LATE);

	/* The clock comes after the sessions */
	fresh(TEN + 600, true);
	usage_set(USAGE_SUPPLY, 1);
	pass(3000);
	ask("usage events 0");
	CHECK_EQ(rows(), 0);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "utc"), 0);
	CHECK_EQ(cell(0, "flags"), USAGE_UNSET | USAGE_OPEN);
	tell_clock();
	ask("usage events 0");
	CHECK_EQ(rows(), 2);
	CHECK_STR(cell_text(1, "kind"), "supply");
	CHECK_EQ(cell(1, "utc"), TEN + 600);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "utc"), TEN + 600);
	CHECK_EQ(cell(0, "flags"), USAGE_LATE | USAGE_OPEN);

	/* It never comes */
	fresh(TEN, true);
	pass(3000);
	usage_close();
	ask("usage hours 0");
	CHECK_EQ(rows(), 2);
	CHECK_EQ(cell(0, "utc"), 0);
	CHECK_EQ(cell(0, "flags"), USAGE_UNSET | USAGE_EARLY);
	CHECK_EQ(cell(0, "span_ms"), 3000);
	ask("usage events 0");
	CHECK_EQ(rows(), 1);
	CHECK_EQ(cell(0, "utc"), 0);

	/* No more are kept than there is room for */
	fresh(TEN, false);
	for (unsigned i = 0; i < 2 * USAGE_ASIDE; i++)
		usage_set(USAGE_SUPPLY, !(i % 2));
	tell_clock();
	usage_restored();
	ask("usage");
	CHECK_EQ(usage.event_end, USAGE_ASIDE);
}

/* The 32-bit uptime wraps after 49 days */
static void wrap(void)
{
	fresh(TEN - 600, true);
	usage_set(USAGE_TOUCH, 1);
	tell_clock();
	for (unsigned i = 0; i < 2; i++) {
		pass(0x7FFFFF00);
		tell_clock();
	}
	/* 512 ms before it */
	CHECK_EQ((uint32_t)up, 0xFFFFFE00U);
	usage_set(USAGE_PANEL, 100);
	pass(1000);
	CHECK_EQ((uint32_t)up, 488);
	usage_set(USAGE_PANEL, 0);
	minutes(120);
	ask("usage events 1");
	CHECK_EQ(rows(), 2);
	CHECK_STR(cell_text(1, "kind"), "lit");
	CHECK_EQ(cell(1, "ms"), 1000);
	CHECK_EQ(cell(1, "utc"), TEN - 600 + 0xFFFFFE00U / 1000);
	ask("usage");
	CHECK_EQ(usage.hour_end, 4);
	ask("usage hours 3");
	CHECK_EQ(cell(0, "span_ms"), HOUR * 1000);
	CHECK_EQ(cell(0, "touch_ms"), HOUR * 1000);
}

static void check_fronts(unsigned hour)
{
	int face = id_of("app", "face"), launcher = id_of("app", "launcher");
	long long lit, light, run0, run1, gpu, kcycles;

	ask("usage hours %u", hour);
	lit = cell(0, "lit_ms");
	light = cell(0, "light");
	run0 = cell(0, "run0_ms");
	run1 = cell(0, "run1_ms");
	gpu = cell(0, "gpu_us");
	CHECK_EQ(lit, 4500);
	CHECK_EQ(light, 275);
	CHECK_EQ(run0, 1750);
	CHECK_EQ(cell(0, "idle_ms"), 1750);
	CHECK_EQ(cell(0, "deep_n"), 2);
	CHECK_EQ(gpu, 350);
	ask("usage apps %u", hour);
	CHECK_EQ(rows(), 2);
	CHECK_EQ(cell(0, "hour"), hour);
	CHECK_EQ(cell(0, "app"), face);
	CHECK_EQ(cell(0, "visits"), 2);
	CHECK_EQ(cell(0, "lit_ms"), 2400);
	CHECK_EQ(cell(0, "light"), 170);
	CHECK_EQ(cell(0, "run_ms"), 650);
	CHECK_EQ(cell(0, "kcycles"), 25000 + 80000);
	CHECK_EQ(cell(0, "gpu_us"), 300);
	CHECK_EQ(cell(1, "app"), launcher);
	CHECK_EQ(cell(1, "visits"), 1);
	CHECK_EQ(cell(1, "lit_ms"), 2100);
	CHECK_EQ(cell(1, "light"), 105);
	CHECK_EQ(cell(1, "run_ms"), 1600);
	CHECK_EQ(cell(1, "kcycles"), 150000 + 20000);

	/* The hour's is theirs and what was done in the dark */
	CHECK_EQ(cell(0, "lit_ms") + cell(1, "lit_ms"), lit);
	CHECK_EQ(cell(0, "light") + cell(1, "light"), light);
	CHECK_EQ(cell(0, "gpu_us") + cell(1, "gpu_us") + 50, gpu);
	CHECK_EQ(cell(0, "run_ms") + cell(1, "run_ms") + usage.part[0].run_us[1] / 1000 - 500,
		 run0 + run1);
	/* So is the threads': all of it is the idle thread's, as no other ran */
	kcycles = run0 * 100 + run1 * 200;
	ask("usage threads %u", hour);
	CHECK_EQ(rows(), 1);
	CHECK_EQ(cell(0, "kcycles"), kcycles);
}

static void fronts(void)
{
	fresh(TEN, true);
	tell_clock();
	set_thread(0, "idle", 0);
	/* The first one told was in front from the start */
	usage_set(USAGE_PANEL, 50);
	pass(500);
	usage_front("face");
	usage_front("face");
	pass(500);
	usage_idle(false, 750000);
	usage_add(USAGE_GPU_US, 300);
	usage_front("launcher");
	pass(2000);
	usage_idle(true, 500000);
	usage_rate(200000000);
	pass(100);
	usage_front("face");
	pass(400);
	usage_set(USAGE_PANEL, 100);
	pass(1000);
	usage_idle(false, 1000000);
	usage_set(USAGE_PANEL, 0);
	/* In the dark, and no visit */
	usage_add(USAGE_GPU_US, 50);
	usage_front("launcher");
	pass(5000);
	usage_idle(true, 4000000);
	usage_rate(200000000);
	usage_front("face");
	check_fronts(0);

	ask("usage events 1");
	CHECK_EQ(rows(), 4);
	CHECK_EQ(cell(0, "detail"), id_of("app", "face"));
	ask("usage events 1");
	CHECK_EQ(cell(0, "utc"), TEN);
	CHECK_EQ(cell(0, "ms"), 1000);
	CHECK_EQ(cell(1, "utc"), TEN + 1);
	CHECK_EQ(cell(1, "ms"), 2100);
	CHECK_EQ(cell(2, "ms"), 1400);
	CHECK_STR(cell_text(3, "kind"), "lit");
	CHECK_EQ(cell(3, "ms"), 4500);
}

static void lit_once(unsigned key, unsigned inputs)
{
	usage_wake(key);
	/* Before the panel is lit it is the wake's own */
	usage_input();
	pass(100);
	usage_set(USAGE_PANEL, 80);
	pass(1000);
	while (inputs--)
		usage_input();
	usage_set(USAGE_PANEL, 0);
	pass(1000);
}

static void wakes(void)
{
	fresh(TEN, true);
	tell_clock();
	lit_once(PMON_WRIST, 0);
	lit_once(PMON_WRIST, 2);
	lit_once(PMON_CROWN, 0);
	lit_once(PMON_LOWER, 1);
	lit_once(PMON_TOUCH, 0);
	/* No source, and one there is not */
	lit_once(0, 0);
	lit_once(PMON_SOURCES, 0);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "wake_wrist"), 2);
	CHECK_EQ(cell(0, "unused"), 1);
	CHECK_EQ(cell(0, "wake_crown"), 1);
	CHECK_EQ(cell(0, "wake_lower"), 1);
	CHECK_EQ(cell(0, "wake_touch"), 1);
	CHECK_EQ(cell(0, "wake_other"), 2);
	ask("usage apps 0");
	CHECK_EQ(rows(), 1);
	CHECK_EQ(cell(0, "app"), USAGE_OTHER);
	CHECK_EQ(cell(0, "visits"), 7);
	CHECK_EQ(id_of("app", "other"), USAGE_OTHER);
	ask("usage events 1");
	CHECK_EQ(rows(), 14);
	CHECK_EQ(cell(1, "detail"), PMON_WRIST);
	CHECK_EQ(cell(1, "extra"), 0);
	CHECK_EQ(cell(3, "detail"), PMON_WRIST);
	CHECK_EQ(cell(3, "extra"), 2);
	CHECK_EQ(cell(5, "detail"), PMON_CROWN);
	CHECK_EQ(cell(11, "detail"), 0);
}

/* What ended each stretch, and how long nothing had been done by then */
static void tails(void)
{
	fresh(TEN, true);
	tell_clock();
	usage_wake(PMON_WRIST);
	usage_set(USAGE_PANEL, 80);
	usage_front("face");
	usage_add(USAGE_FRAMES, 3);
	pass(5000);
	usage_ended(USAGE_END_LOWERED);
	usage_set(USAGE_PANEL, 0);
	usage_add(USAGE_FRAMES, 1);
	pass(1000);

	/* The last input is in the launcher, and the face comes back by itself */
	usage_wake(PMON_CROWN);
	usage_set(USAGE_PANEL, 80);
	pass(1000);
	usage_input();
	usage_front("launcher");
	pass(2000);
	usage_input();
	usage_input();
	pass(3000);
	usage_front("face");
	pass(4000);
	usage_ended(USAGE_END_TIMEOUT);
	usage_set(USAGE_PANEL, 0);

	/* An input at the last moment keeps it lit, and then the watch restarts */
	usage_set(USAGE_PANEL, 80);
	pass(100);
	usage_ended(USAGE_END_TIMEOUT);
	usage_input();
	pass(200);
	usage_close();

	ask("usage hours 0");
	CHECK_EQ(cell(0, "unused"), 1);
	CHECK_EQ(cell(0, "unused_ms"), 5000);
	ask("usage apps 0");
	CHECK_EQ(cell(0, "app"), id_of("app", "face"));
	ask("usage apps 0");
	CHECK_EQ(cell(0, "tail_ms"), 5000 + 4000 + 200);
	CHECK_EQ(cell(0, "inputs"), 1 + 1);
	CHECK_EQ(cell(0, "frames"), 3);
	CHECK_EQ(cell(1, "tail_ms"), 0);
	CHECK_EQ(cell(1, "inputs"), 2);
	ask("usage events 1");
	CHECK_STR(cell_text(1, "kind"), "lit");
	CHECK_EQ(cell(1, "detail"), PMON_WRIST);
	CHECK_EQ(cell(1, "extra"), 0);
	CHECK_EQ(cell(1, "end"), USAGE_END_LOWERED);
	CHECK_EQ(cell(1, "tail_ms"), 5000);
	CHECK_EQ(cell(4, "end"), 0);
	CHECK_EQ(cell(5, "detail"), PMON_CROWN);
	CHECK_EQ(cell(5, "extra"), 3);
	CHECK_EQ(cell(5, "end"), USAGE_END_TIMEOUT);
	CHECK_EQ(cell(5, "tail_ms"), 7000);
	CHECK_EQ(cell(7, "extra"), 1);
	CHECK_EQ(cell(7, "end"), USAGE_END_OTHER);
	CHECK_EQ(cell(7, "tail_ms"), 200);
}

/* A wait in the dark, as the port and the recorder tell it */
static void wait_ends(bool deep, uint32_t us, enum usage_by by, const char *device)
{
	pass(us / 1000);
	usage_woken(by, device);
	usage_idle(deep, us);
}

/* How often what woke the CPU, from "deep" sleep or "idle" waits */
static long long woke(const char *kind, const char *name, const char *from)
{
	int id = id_of(kind, name);

	ask("usage wakes 0");
	for (unsigned i = 0; id >= 0 && i < rows(); i++) {
		if (cell(i, "source") == id)
			return cell(i, from);
	}
	return -1;
}

static void wakers(void)
{
	char name[] = "gui";

	fresh(TEN, true);
	tell_clock();
	/* Its own wait is the deadline, or known to end after the tick that came */
	usage_deadline(name, 0);
	wait_ends(true, 5000, USAGE_BY_DEADLINE, NULL);
	usage_deadline(name, 5000);
	wait_ends(false, 4500, USAGE_BY_TICK, NULL);
	usage_deadline(name, 5000);
	wait_ends(false, 2000, USAGE_BY_TICK, NULL);
	/* Something else ends the wait, and what is told holds for one only */
	usage_deadline(name, 0);
	wait_ends(true, 3000, USAGE_BY_DEVICE, "touch@38");
	wait_ends(true, 3000, USAGE_BY_DEADLINE, NULL);
	wait_ends(true, 3000, USAGE_BY_SEVERAL, NULL);
	usage_idle(true, 0);
	usage_idle(false, 0);
	/* Another name at the same address */
	memcpy(name, "abc", sizeof(name));
	usage_deadline(name, 0);
	wait_ends(false, 1000, USAGE_BY_DEADLINE, NULL);

	/* Not with the panel lit */
	usage_set(USAGE_PANEL, 50);
	wait_ends(false, 1000, USAGE_BY_DEVICE, "touch@38");
	usage_set(USAGE_PANEL, 0);

	CHECK_EQ(woke("wait", "gui", "deep"), 1);
	CHECK_EQ(woke("wait", "gui", "idle"), 1);
	CHECK_EQ(woke("wait", "abc", "idle"), 1);
	CHECK_EQ(woke("irq", "touch@38", "deep"), 1);
	CHECK_EQ(woke("irq", "touch@38", "idle"), 0);
	CHECK_EQ(woke("wake", "timer", "deep"), 1);
	CHECK_EQ(woke("wake", "timer", "idle"), 1);
	CHECK_EQ(woke("wake", "several", "deep"), 1);
	CHECK_EQ(woke("wake", "unknown", "deep"), 1);
	CHECK_EQ(woke("wake", "unknown", "idle"), 1);
	ask("usage wakes 0");
	CHECK_EQ(rows(), 6);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "deep_n"), 5);
}

/* Light waits in the dark by the idle policy's reason, each told for the wait after it */
static void shallow(void)
{
	static const struct {
		enum pmon_reason reason;
		uint32_t us;
	} waits[] = {
		{ PMON_WINDOW, 1000 },	       { PMON_FLOOR, 2000 },
		{ PMON_RADIO_ACTIVE, 10000 },  { PMON_CONSTRAINT, 20000 },
		{ PMON_PREDICTED, 100000 },    { PMON_TRANSITION_COST, 200000 },
		{ PMON_UNCALIBRATED, 300000 },
	};

	fresh(TEN, true);
	for (size_t i = 0; i < sizeof(waits) / sizeof(waits[0]); i++) {
		pmon_choice(waits[i].reason, 0, 0, 0, 0);
		wait_ends(false, waits[i].us, USAGE_BY_UNKNOWN, NULL);
	}
	/* No reason, a deep sleep, and one with the panel lit */
	wait_ends(false, 50000, USAGE_BY_UNKNOWN, NULL);
	pmon_choice(PMON_RETAIN, 0, 0, 0, 0);
	wait_ends(true, 70000, USAGE_BY_UNKNOWN, NULL);
	usage_set(USAGE_PANEL, 50);
	pmon_choice(PMON_WINDOW, 0, 0, 0, 0);
	wait_ends(false, 80000, USAGE_BY_UNKNOWN, NULL);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "wait_timer_ms"), 3);
	CHECK_EQ(cell(0, "wait_radio_ms"), 10);
	CHECK_EQ(cell(0, "wait_device_ms"), 20);
	CHECK_EQ(cell(0, "wait_cost_ms"), 300);
	CHECK_EQ(cell(0, "wait_other_ms"), 350);
	CHECK_EQ(cell(0, "idle_ms"), 683 + 80);
	CHECK_EQ(cell(0, "deep_ms"), 70);
	CHECK_EQ(cell(0, "dark_deep_ms"), 70);
	/* A lit panel's is not the dark's */
	wait_ends(true, 40000, USAGE_BY_UNKNOWN, NULL);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "deep_ms"), 110);
	CHECK_EQ(cell(0, "dark_deep_ms"), 70);
}

static void builds(void)
{
	fresh(TEN, true);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "build"), USAGE_OTHER);
	usage_build("0.0.1-1234567");
	ask("usage hours 0");
	CHECK_EQ(cell(0, "build"), 0);
	CHECK_EQ(id_of("build", "0.0.1-1234567"), 0);
}

static long long cycles_of(const char *name, const char *column)
{
	int id = id_of("thread", name);

	ask("usage threads 0");
	for (unsigned i = 0; i < rows(); i++) {
		if (cell(i, "thread") == id)
			return cell(i, column);
	}
	return -1;
}

static long long kcycles_of(const char *name)
{
	return cycles_of(name, "kcycles");
}

/* What a thread ran before the panel's light changed, it ran in that light */
static void dark_cycles(void)
{
	fresh(TEN, true);
	tell_clock();
	set_thread(0, "idle", 0);
	set_thread(1, "gui", 1000000);
	pass(100);
	usage_set(USAGE_PANEL, 50);
	set_thread(1, "gui", 3000000);
	pass(100);
	usage_set(USAGE_PANEL, 70);
	set_thread(1, "gui", 5000000);
	pass(100);
	usage_set(USAGE_PANEL, 0);
	set_thread(1, "gui", 5500000);
	pass(100);
	CHECK_EQ(kcycles_of("gui"), 5500);
	CHECK_EQ(cycles_of("gui", "dark_kcycles"), 1500);
	/* 100 ms awake are 10 million cycles */
	CHECK_EQ(kcycles_of("idle"), 40000 - 5500);
	CHECK_EQ(cycles_of("idle", "dark_kcycles"), 20000 - 1500);
}

static void thread_cycles(void)
{
	fresh(TEN, true);
	tell_clock();
	pass(1000);
	usage_idle(false, 900000);
	/* 100 ms awake are 10 million cycles */
	set_thread(0, "idle", 999);
	set_thread(1, "gui", 4000000);
	set_thread(2, "link,1", 1000000);
	set_thread(3, "", 500000);
	CHECK_EQ(kcycles_of("gui"), 4000);
	CHECK_EQ(kcycles_of("link_1"), 1000);
	CHECK_EQ(kcycles_of("unnamed"), 500);
	CHECK_EQ(kcycles_of("idle"), 4500);

	/* Only what is new, also for one that ended with another in its place */
	set_thread(1, "gui", 4500000);
	set_thread(2, "link,1", 200000);
	set_thread(3, "worker", 700000);
	CHECK_EQ(kcycles_of("gui"), 4500);
	CHECK_EQ(kcycles_of("link_1"), 1200);
	CHECK_EQ(kcycles_of("unnamed"), 500);
	CHECK_EQ(kcycles_of("worker"), 700);
	CHECK_EQ(kcycles_of("idle"), 3100);

	/* Never less than nothing */
	set_thread(1, "gui", 40000000);
	CHECK_EQ(kcycles_of("idle"), -1);

	/* More threads than are followed; the others stay in the rest */
	fresh(TEN, true);
	tell_clock();
	pass(1000);
	set_thread(0, "idle", 0);
	for (unsigned i = 1; i < 64; i++)
		set_thread(i, "pool", 1000000);
	CHECK_EQ(kcycles_of("pool"), (USAGE_TASKS - 1) * 1000);
	CHECK_EQ(kcycles_of("idle"), 100000 - (USAGE_TASKS - 1) * 1000);
}

static void names(void)
{
	char name[40];

	fresh(TEN, true);
	tell_clock();
	usage_set(USAGE_PANEL, 100);
	usage_front("a name, that is longer than is kept");
	pass(1000);
	CHECK_EQ(id_of("app", "a name_ that is longer "), 0);
	CHECK_EQ(id_of("app", "other"), -1);
	for (unsigned i = 1; i < CONFIG_JANUS_USAGE_NAMES + 3; i++) {
		snprintf(name, sizeof(name), "app%u", i);
		usage_front(name);
		pass(10);
	}
	/* Known ones are still told apart */
	usage_front("app1");
	pass(10);
	CHECK_EQ(id_of("app", "app1"), 1);
	CHECK_EQ(id_of("app", "other"), USAGE_OTHER);
	CHECK_EQ(id_of("thread", "other"), -1);
	ask("usage apps 0");
	CHECK_EQ(rows(), USAGE_IDS);
	CHECK_EQ(cell(1, "visits"), 2);
	CHECK_EQ(cell(CONFIG_JANUS_USAGE_NAMES, "app"), USAGE_OTHER);
	CHECK_EQ(cell(CONFIG_JANUS_USAGE_NAMES, "visits"), 1);
	CHECK_EQ(cell(CONFIG_JANUS_USAGE_NAMES, "lit_ms"), 30);
}

static void rates(void)
{
	fresh(TEN, true);
	for (unsigned i = 0; i < USAGE_RATES + 2; i++) {
		usage_rate(100000000 + i * 1000000);
		pass(1000);
	}
	usage_rate(101000000);
	pass(500);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "run0_ms"), 1000);
	CHECK_EQ(cell(0, "run1_ms"), 1500);
	CHECK_EQ(cell(0, "run2_ms"), 1000);
	CHECK_EQ(cell(0, "run3_ms"), 3000);

	/* A sleep the uptime does not have yet is not taken twice */
	fresh(TEN, true);
	pass(10);
	ask("usage hours 0");
	usage_idle(true, 50000);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "run0_ms"), 10);
	pass(50);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "run0_ms"), 10);
	pass(5);
	ask("usage hours 0");
	CHECK_EQ(cell(0, "run0_ms"), 15);
	CHECK_EQ(cell(0, "deep_ms"), 50);
}

void test_count(void)
{
	recorder();
	columns();
	hours();
	parts();
	aside();
	wrap();
	fronts();
	wakes();
	tails();
	wakers();
	shallow();
	builds();
	thread_cycles();
	dark_cycles();
	names();
	rates();
}
