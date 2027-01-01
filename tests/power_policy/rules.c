// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Run the same policy decisions with only the portable layer's include paths.
 */

#include "harness.h"
#include "power/display.h"
#include "power/forecast.h"
#include "power/idle.h"
#include "power/governor.h"
#include "power/latency.h"
#include "power/level.h"
#include "power/panel.h"
#include "power/preferences.h"

static void test_preferences(void)
{
	struct power_preferences user = { 45, 80, true };
	struct power_preferences effective;

	CHECK(!power_below(false, 21, 21, 3));
	CHECK(power_below(false, 20, 21, 3));
	CHECK(power_below(true, 23, 21, 3));
	CHECK(!power_below(true, 24, 21, 3));
	CHECK(!power_below(false, 6, 6, 3));
	CHECK(power_below(false, 5, 6, 3));
	CHECK(power_below(true, 8, 6, 3));
	CHECK(!power_below(true, 9, 6, 3));
	CHECK(!power_below(true, 100, 99, 3));
	CHECK(!power_below(true, 0, 0, 3));
	effective = power_effective(user, false);
	CHECK(effective.wrist && effective.seconds == 45 && effective.percent == 80);
	effective = power_effective(user, true);
	CHECK(!effective.wrist);
	CHECK(effective.seconds == 5 && effective.percent == 25);
	user.percent = 12;
	user.seconds = 3;
	user.wrist = false;
	effective = power_effective(user, true);
	CHECK(effective.percent == 12 && effective.seconds == 3);
	effective = power_effective(user, false);
	CHECK(!effective.wrist && effective.percent == 12);
}

static void test_display(void)
{
	struct display_activity a = {
		.now_ms = 40,
		.inactive_ms = 500,
		.timeout_ms = 10000,
		.wrist = true,
	};
	struct display_gesture lower = { DISPLAY_LOWER, 0, UINT32_MAX - 199 };
	struct display_gesture g = lower;

	CHECK(display_decide(&g, &a) == DISPLAY_LOWER);
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	a.protected_view = true;
	g = lower;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	a.protected_view = false;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	/* The screen was lit only now. The arm is down all the same once the clock is checked. */
	a.inactive_ms = DISPLAY_LEAST_MS - 1;
	g = lower;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	a.inactive_ms = DISPLAY_LEAST_MS;
	CHECK(display_decide(&g, &a) == DISPLAY_LOWER);
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	/* An interaction after the arm began to go down wins. That the screen was lit is none. */
	a.inactive_ms = 240;
	g = lower;
	CHECK(display_decide(&g, &a) == DISPLAY_LOWER);
	a.used = true;
	g = lower;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	a.inactive_ms = 241;
	g = lower;
	CHECK(display_decide(&g, &a) == DISPLAY_LOWER);
	/* An arm put back ends a look only if nobody used the watch, however long ago */
	lower.put_back = true;
	g = lower;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	a.used = false;
	g = lower;
	CHECK(display_decide(&g, &a) == DISPLAY_LOWER);
	lower.put_back = false;
	a.used = true;
	a.inactive_ms = a.timeout_ms;
	a.keep_visible = true;
	g = lower;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	a.keep_visible = false;
	a.interacting = true;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	a.interacting = false;
	CHECK(display_decide(&g, &a) == DISPLAY_TIMEOUT);
	/* Watched there is no time-out, however long, but the arm that goes down darkens it */
	a.watched = true;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	a.inactive_ms = 300000;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	g = lower;
	CHECK(display_decide(&g, &a) == DISPLAY_LOWER);
	a.watched = false;
	CHECK(display_decide(&g, &a) == DISPLAY_TIMEOUT);
	a.timeout_ms = 0;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	a.dark = true;
	g = (struct display_gesture){ .action = DISPLAY_RAISE, .at_ms = 60 };
	CHECK(display_decide(&g, &a) == DISPLAY_RAISE);
	g = (struct display_gesture){ .action = DISPLAY_RAISE, .at_ms = 61 };
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	/* Asked to light it: with gestures off, too, before a gesture, and nothing to a lit one */
	a.asked = true;
	a.wrist = false;
	CHECK(display_decide(&g, &a) == DISPLAY_LIGHT);
	a.wrist = true;
	g = (struct display_gesture){ .action = DISPLAY_RAISE, .at_ms = 60 };
	CHECK(display_decide(&g, &a) == DISPLAY_LIGHT);
	CHECK(g.action == DISPLAY_KEEP);
	a.dark = false;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	/* A turn has the dark screen ready, unless gestures are off. The raise itself goes first */
	a.asked = false;
	a.turning = true;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
	a.dark = true;
	CHECK(display_decide(&g, &a) == DISPLAY_PREPARE);
	CHECK(display_decide(&g, &a) == DISPLAY_PREPARE);
	g = (struct display_gesture){ .action = DISPLAY_RAISE, .at_ms = 60 };
	CHECK(display_decide(&g, &a) == DISPLAY_RAISE);
	a.asked = true;
	CHECK(display_decide(&g, &a) == DISPLAY_LIGHT);
	a.asked = false;
	a.wrist = false;
	CHECK(display_decide(&g, &a) == DISPLAY_KEEP);
}

/* Devices that take a while, or fail */
static struct {
	bool held, awake, powered;
	int resumes, suspends;
	int answer;
} s_panel;

static void panel_hold(bool on)
{
	CHECK(s_panel.held != on);
	s_panel.held = on;
}

static void panel_wake(bool on)
{
	CHECK(s_panel.awake != on);
	s_panel.awake = on;
}

static int panel_resume(void)
{
	CHECK(s_panel.held);
	s_panel.resumes++;
	s_panel.powered = true;
	return s_panel.answer;
}

static void panel_suspend(void)
{
	CHECK(s_panel.held && s_panel.powered && s_panel.answer != -EINPROGRESS);
	s_panel.suspends++;
	s_panel.powered = false;
}

static void test_panel(void)
{
	static const struct panel_ops ops = { panel_hold, panel_wake, panel_resume, panel_suspend };
	struct panel_power p = { 0 };
	int rc;

	/* Nothing is asked for: nothing happens */
	CHECK(!panel_dark(&p, &ops, false, false, &rc) && rc == 0);
	CHECK(!s_panel.held && s_panel.resumes == 0 && s_panel.suspends == 0);

	/* A press: lit once the devices are ready, although it is asked for only once */
	s_panel.answer = -EINPROGRESS;
	CHECK(!panel_dark(&p, &ops, true, false, &rc));
	CHECK(!panel_dark(&p, &ops, false, false, &rc));
	CHECK(s_panel.awake);
	s_panel.answer = 0;
	CHECK(panel_dark(&p, &ops, false, false, &rc) && rc == 0);
	CHECK(s_panel.awake && !s_panel.held && s_panel.powered && !p.up && !p.lighting);

	/* A turn that comes to nothing: ready, dark all the time, and without power again. The
	 * processor is not told of a screen that is lit */
	s_panel.awake = s_panel.powered = false;
	s_panel.answer = -EINPROGRESS;
	CHECK(!panel_dark(&p, &ops, false, true, &rc));
	s_panel.answer = 0;
	CHECK(!panel_dark(&p, &ops, false, true, &rc));
	CHECK(!panel_dark(&p, &ops, false, true, &rc));
	CHECK(s_panel.held && !s_panel.awake && s_panel.powered && s_panel.suspends == 0);
	CHECK(!panel_dark(&p, &ops, false, false, &rc) && rc == 0);
	CHECK(!s_panel.held && !s_panel.powered && s_panel.suspends == 1);
	CHECK(!panel_dark(&p, &ops, false, false, &rc) && s_panel.suspends == 1);

	/* One that is over before the devices are ready: only then can they be suspended */
	s_panel.answer = -EINPROGRESS;
	CHECK(!panel_dark(&p, &ops, false, true, &rc));
	CHECK(!panel_dark(&p, &ops, false, false, &rc));
	CHECK(s_panel.held && s_panel.suspends == 1);
	s_panel.answer = 0;
	CHECK(!panel_dark(&p, &ops, false, false, &rc));
	CHECK(!s_panel.held && s_panel.suspends == 2);

	/* A raise after it: lit in the same turn, as the devices are ready */
	CHECK(!panel_dark(&p, &ops, false, true, &rc));
	CHECK(panel_dark(&p, &ops, true, false, &rc) && rc == 0);
	CHECK(s_panel.awake && !s_panel.held && s_panel.suspends == 2);

	/* Devices that fail are tried once for a turn, with nothing to report, and the next one */
	s_panel.awake = false;
	s_panel.answer = -EIO;
	s_panel.resumes = 0;
	CHECK(!panel_dark(&p, &ops, false, true, &rc) && rc == 0);
	CHECK(!panel_dark(&p, &ops, false, true, &rc) && rc == 0);
	CHECK(s_panel.resumes == 1 && s_panel.suspends == 3 && !s_panel.held);
	/* But a press tries them again, even during that turn */
	CHECK(!panel_dark(&p, &ops, true, true, &rc) && rc == -EIO);
	CHECK(s_panel.resumes == 2 && s_panel.suspends == 4 && !s_panel.held && !s_panel.awake);
	CHECK(!panel_dark(&p, &ops, false, false, &rc) && rc == 0);
	s_panel.answer = 0;
	CHECK(!panel_dark(&p, &ops, false, true, &rc));
	CHECK(s_panel.resumes == 3 && s_panel.held);
	CHECK(panel_dark(&p, &ops, true, true, &rc));
}

static void test_prediction(void)
{
	struct power_cadence source = { 0 };
	uint32_t now = UINT32_MAX - 130;
	struct idle_cost cost = { .overhead_us = 9000 };

	/* An isolated IRQ cannot shorten any interval. Cross uptime wrap
	 * while learning the recurring cadence of a short sensor batch. */
	for (int i = 0; i < 3; i++) {
		power_observe_irq(&source, now);
		CHECK(power_irq_budget(&source, now, 160000) == 160000);
		now += 80;
	}
	power_observe_irq(&source, now);
	CHECK(power_irq_budget(&source, now, 160000) == 68000);
	CHECK(power_irq_budget(&source, now + 15, 160000) == 53000);
	CHECK(power_irq_budget(&source, now + 79, 160000) == 0);
	CHECK(power_irq_budget(&source, now + 2, 9000) == 9000);
	CHECK(power_irq_budget(&source, now + 93, 160000) == 160000);
	CHECK(power_irq_budget(&source, now, 60000000) == 60000000);
	CHECK(power_irq_budget(&source, now, UINT32_MAX) == UINT32_MAX);
	CHECK(!idle_fits(power_irq_budget(&source, now, 160000), idle_min_us(&cost, 30000, 16),
			 12000));
	CHECK(idle_fits(160000, idle_min_us(&cost, 30000, 16), 12000));

	/* A new producer cadence must establish itself independently. */
	power_observe_irq(&source, now += 200);
	CHECK(power_irq_budget(&source, now, 400000) == 400000);
	power_observe_irq(&source, now += 198);
	power_observe_irq(&source, now += 202);
	CHECK(idle_fits(power_irq_budget(&source, now, 400000), idle_min_us(&cost, 30000, 16),
			12000));
	idle_observe(&cost, 140, 0);
	CHECK(cost.overhead_us == 9000);
	CHECK(!idle_fits(power_irq_budget(&source, now, 400000), idle_min_us(&cost, 30000, 16),
			 12000));
	idle_observe(&cost, 9000, 850000);
	CHECK(!cost.penalty);
	CHECK(idle_min_us(&cost, 900000, 16) == 900000);
	power_observe_irq(&source, now += 3);
	CHECK(power_irq_budget(&source, now, 400000) == 400000);
	power_observe_irq(&source, now += 60000);
	CHECK(!source.matches);
	CHECK(idle_fits(42000, 30000, 12000));
	CHECK(!idle_fits(41999, 30000, 12000));
	CHECK(!idle_fits(UINT32_MAX, UINT32_MAX, 1));
	CHECK(!idle_fits(1, 0, 1000));
}

static void test_idle_cost(void)
{
	struct idle_retry retry = { .failed_at = UINT32_MAX - 50, .waiting = true };
	struct idle_cost cost = { 0 };

	CHECK(!idle_can_arm(&retry, 48));
	CHECK(idle_can_arm(&retry, 49));
	CHECK(idle_can_arm(&retry, 0));
	CHECK(idle_min_us(&cost, 8000, 16) == 8000);
	idle_observe(&cost, 1000, 800000);
	CHECK(idle_min_us(&cost, 8000, 16) == 16000);
	idle_observe(&cost, 1000, 0);
	CHECK(idle_min_us(&cost, 8000, 16) == 32000);
	idle_observe(&cost, 1800, 500000);
	CHECK(idle_min_us(&cost, 8000, 16) == 17600);
	for (int i = 0; i < 16; i++)
		idle_observe(&cost, 9000, 100);
	CHECK(idle_min_us(&cost, 8000, 16) == 500000);
}

static void test_recheck(void)
{
	const uint32_t waits[] = { 10000,  20000,  40000,   80000,  160000,
				   320000, 640000, 1000000, 1000000 };
	struct idle_recheck recheck = { .declined = true };
	uint32_t total = 0;

	/* One look follows a declined handoff, then the state itself tells. */
	for (unsigned i = 0; i < sizeof(waits) / sizeof(waits[0]); i++) {
		/* Interrupts that end a wait early do not make the next one longer. */
		for (int early = 0; early < 5; early++)
			CHECK(idle_recheck_us(&recheck) == waits[i]);
		CHECK(!recheck.declined && !recheck.expired);
		recheck.expired = true;
		/* A part that is busy for longer costs at most as long again. */
		CHECK(!i || waits[i] == IDLE_RECHECK_LAST_US ||
		      waits[i] <= total + IDLE_RECHECK_FIRST_US);
		total += waits[i];
	}
	recheck = (struct idle_recheck){ 0 };
	CHECK(idle_recheck_us(&recheck) == IDLE_RECHECK_FIRST_US);
}

static void test_governor(void)
{
	struct power_governor g = { 0 };
	const struct power_load_limits limits = { 800, 300, 3, 300 };
	unsigned rate = 0;

	for (int i = 0; i < 3; ++i) {
		CHECK(power_next_rate(&g, &limits, rate, 3, 0, 299, false) == rate);
		CHECK(power_next_rate(&g, &limits, rate, 3, 0, 0, false) == rate);
		CHECK(power_next_rate(&g, &limits, rate, 3, 0, 300, false) == rate);
		for (int n = 0; n < 3; ++n)
			rate = power_next_rate(&g, &limits, rate, 3, 0, 100, false);
		CHECK(rate == i + 1U);
	}
	CHECK(power_next_rate(&g, &limits, rate, 3, 0, 0, false) == 3);
	CHECK(power_next_rate(&g, &limits, rate, 3, 0, 800, false) == 3);
	CHECK(power_next_rate(&g, &limits, rate, 3, 0, 801, false) == 2);
	CHECK(power_next_rate(&g, &limits, rate, 3, 0, -1, false) == 0);
	CHECK(power_next_rate(&g, &limits, rate, 3, 0, 1001, false) == 0);
	CHECK(power_next_rate(&g, &limits, 0, 3, 0, 1000, false) == 0);
	CHECK(power_next_rate(&g, &limits, rate, 3, 0, 0, true) == 0);
	power_boost(&g, UINT32_MAX - 200);
	CHECK(power_next_rate(&g, &limits, rate, 3, 98, 300, false) == 0);
	power_boost(&g, 98);
	CHECK(power_next_rate(&g, &limits, rate, 3, 397, 300, false) == 0);
	CHECK(power_next_rate(&g, &limits, rate, 3, 398, 300, false) == 3);
}

void test_power_rules(void)
{
	test_governor();
	test_preferences();
	test_display();
	test_panel();
	test_idle_cost();
	test_recheck();
	test_prediction();
}
