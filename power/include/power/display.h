/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Power rules for user activity and one-shot display gestures.
 */

/**
 * @file
 * @brief Resolve gesture and timeout requests against the current display and user activity.
 */
#ifndef JANUS_POWER_DISPLAY_H
#define JANUS_POWER_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

/**
 * The least time an arm that goes down leaves a display lit, in milliseconds. The port needs 100 of
 * them to check the clock of its deep sleep, and has none in the dark that follows without.
 */
#define DISPLAY_LEAST_MS 150U

/** Automatic changes only. Direct hardware wake and shutdown have precedence. */
enum display_action {
	DISPLAY_KEEP,
	DISPLAY_RAISE,
	/** Something has to be seen now: a request of the watch's own, not of the wrist. */
	DISPLAY_LIGHT,
	/** Stay dark, but be ready to light at once: a raise may follow. */
	DISPLAY_PREPARE,
	DISPLAY_LOWER,
	DISPLAY_TIMEOUT,
};

/** One pending gesture. Times are wrapping monotonic milliseconds. */
struct display_gesture {
	enum display_action action;
	uint32_t at_ms;
	uint32_t since_ms;
	bool put_back; /**< Lowered to a pose that may be a view. */
};

/** Snapshot taken after processing direct input. */
struct display_activity {
	uint32_t now_ms; /**< Same clock as the gesture. */
	uint32_t inactive_ms; /**< Time since the most recent interaction or wake. */
	uint32_t timeout_ms; /**< Zero disables automatic timeout. */
	bool used; /**< An interaction since the display was lit. */
	bool dark; /**< No interactive screen. */
	bool wrist; /**< Gestures enabled at decision time. */
	bool turning; /**< The wrist turns toward its wearer, who may raise it. */
	bool asked; /**< Something has to be seen. Independent of @c wrist, as no gesture. */
	bool interacting; /**< Active or just delivered input, including stationary contact. */
	bool protected_view; /**< A modal or a transition protects against wrist lowering. */
	bool keep_visible; /**< A foreground operation requires continuous visibility. */
	/** What is shown is looked at without a touch. No time-out then, and the wrist as ever. */
	bool watched;
};

/**
 * @brief Consume a gesture once and decide whether to change the display.
 * @param pending Pending gesture on the display executor, zero when absent. It stays pending on a
 *                display that was lit less than @ref DISPLAY_LEAST_MS ago.
 * @param activity Current user and display state.
 * @return The permitted action for this turn.
 *
 * Tolerate one sample of forward timestamp error. Durations are below
 * half the wrapping clock range. An interaction since the first away
 * sample wins even when delivery spans several batches. The wake is none,
 * so an arm that went down before the display was lit blanks it. An arm
 * put back does so only if there was no interaction since the wake.
 */
static inline enum display_action display_decide(struct display_gesture *pending,
						 const struct display_activity *activity)
{
	struct display_gesture event = *pending;
	uint32_t age = activity->now_ms - event.at_ms;
	bool fresh = activity->wrist && (age < 500 || age >= UINT32_MAX - 19);

	pending->action = DISPLAY_KEEP;
	if (activity->interacting)
		return DISPLAY_KEEP;
	if (activity->dark && activity->asked)
		return DISPLAY_LIGHT;
	if (activity->dark && fresh && event.action == DISPLAY_RAISE)
		return DISPLAY_RAISE;
	if (activity->dark)
		return activity->wrist && activity->turning ? DISPLAY_PREPARE : DISPLAY_KEEP;
	if (activity->keep_visible)
		return DISPLAY_KEEP;
	if (fresh && event.action == DISPLAY_LOWER && !activity->protected_view &&
	    (!activity->used ||
	     (!event.put_back && activity->now_ms - event.since_ms < activity->inactive_ms))) {
		if (activity->inactive_ms >= DISPLAY_LEAST_MS)
			return DISPLAY_LOWER;
		*pending = event;
		return DISPLAY_KEEP;
	}
	if (!activity->watched && activity->timeout_ms &&
	    activity->inactive_ms >= activity->timeout_ms)
		return DISPLAY_TIMEOUT;
	return DISPLAY_KEEP;
}

#endif
