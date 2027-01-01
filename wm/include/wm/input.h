/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The events of the crown and the side key, for the layer on top alone.
 *
 * The port turns what the crown and the side key did into a wm_input and hands it to wm_input(),
 * which gives it to the layer on top and to no other layer: each says what a press and a turn do
 * while it is on top, or leaves them to nobody. Nothing here looks at a layer's name, and no event
 * falls through to a layer below the one on top. All of it on the gui thread.
 *
 * A side press is the one event that has a meaning all layers share: one that the layer on top
 * leaves goes to the function of wm_side_register(), unless that layer is modal.
 *
 * A finger that presses the crown turns it a little: before the press is seen, while the key is
 * down and as it lets go. wm_input() keeps that from every layer, so that no layer, page or port
 * has to know of it (docs/architecture/input.md, "A turn that belongs to a press").
 */
#ifndef WM_INPUT_H
#define WM_INPUT_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The phases of a detent, as the crown's encoder has contacts between two of them. */
#define WM_CROWN_DETENT 4

/** What the crown or the side key did. */
enum wm_input_kind {
	/** The crown turned. */
	WM_INPUT_CROWN_TURN,
	/** The crown was pressed. */
	WM_INPUT_CROWN_PRESS,
	/** The side key was pressed and let go, before the hold that is the power menu's. */
	WM_INPUT_SIDE_PRESS,
};

/** An event of the crown or the side key. */
struct wm_input {
	/** Which kind. */
	enum wm_input_kind kind;
	/** For a turn: how many detents, signed. */
	int steps;
	/** For a turn: how many phases, #WM_CROWN_DETENT to a detent, signed, finer than steps. */
	int phases;
};

/**
 * @brief Give an event to the layer on top; once.
 *
 * A press goes there at once. So does a turn that is going on. The first contacts of a turn wait
 * until they are a whole detent or keep coming, or for a short time in which a press would show
 * them to be the finger's. They then go on as one event with their sums, to the layer that was on
 * top as they began, or to none if it is not on top any more. What belongs to a press goes to no
 * layer.
 *
 * A side press goes to the layer on top at once. If that leaves it, it goes to the function of
 * wm_side_register(). One whose key went down before a modal layer came goes to nobody: it was not
 * meant for what has just come up.
 *
 * @param ev The event.
 * @return Whether the layer on top took it, or for a turn what waited with it; for a side press,
 *         or else the function did. False with no layer, with a layer without an input handler and
 *         with one that left it; and for a turn that waits, which may still be delivered later, or
 *         that belongs to a press.
 */
bool wm_input(const struct wm_input *ev);

/**
 * @brief Tell whether an event is a press of either key.
 *
 * For what both keys close, as nobody waits for an answer: an alert, or what the user has opened.
 *
 * @param ev The event.
 * @return True for a crown press and a side press.
 */
static inline bool wm_input_press(const struct wm_input *ev)
{
	return ev->kind == WM_INPUT_CROWN_PRESS || ev->kind == WM_INPUT_SIDE_PRESS;
}

/** What a side press does that the layer on top leaves. */
struct wm_side_ops {
	/** The press. Not asked while a modal layer is on top or there is no layer. Returns whether
	 * it did anything. */
	bool (*open)(void);
	/**
	 * The key is down, and that press may come: what it takes can be made ready, unseen. Then
	 * false once the key is up and its press, if there was one, has been delivered. It may come
	 * without a true before it. NULL if nothing is to be made ready.
	 */
	void (*ready)(bool down);
};

/**
 * @brief Set what a side press does that the layer on top leaves.
 *
 * @param ops Kept, not copied. NULL, and such a press has no effect.
 */
void wm_side_register(const struct wm_side_ops *ops);

/**
 * @brief Tell whether the side key is down.
 *
 * For the port: as it goes down for a press that counts, and after the press, or after a hold that
 * was none, as it is up again. A press may come without it.
 *
 * @param down Whether the key is down.
 */
void wm_side_key(bool down);

/**
 * @brief Tell whether the crown's key is down.
 *
 * For the port, whenever that differs from what it told last, before the events of the same poll;
 * also for a press that only woke the screen and is no event, as that finger turns the crown too.
 * No layer hears of it. A press without it counts as one of no length.
 *
 * @param down Whether the key is down.
 */
void wm_crown_key(bool down);

#ifdef __cplusplus
}
#endif

#endif /* WM_INPUT_H */
