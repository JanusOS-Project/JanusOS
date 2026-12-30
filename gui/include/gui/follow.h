/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief A position on the screen that follows the crown.
 *
 * The crown comes in contacts, four to a detent, close together as it snaps into the detent and
 * then none until the next one. Shown as it comes, a slow turn is a row of short jumps with a rest
 * after each. This follows at the pace of the turn instead: it takes about as long to arrive as the
 * crown takes from one detent to the next, so that it is still on its way when the next one comes,
 * and it arrives sooner the faster the crown turns. Once the next detent is overdue the turn is
 * over, and it goes the rest of the way at once.
 *
 * It never passes where the crown has got to, keeps its speed when that changes, and can be turned
 * round at any time. Arithmetic only: it allocates nothing, and times are in ms of one clock that
 * may wrap. The state is the owner's; all 0 is at rest at 0.
 */
#ifndef GUI_FOLLOW_H
#define GUI_FOLLOW_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Positions are in 1/256 of the owner's unit: a px, an option, a step of a zoom. */
#define GUI_FOLLOW_ONE 256

/** A turn of which no contact has come for so long, in ms, is over, however slow it was. */
#define GUI_FOLLOW_OVER_MS 500

/**
 * How closely a position follows, by the time it takes to arrive once the crown has stopped. A
 * closer one shows the detents more.
 */
struct gui_follow_pace {
	/** In percent of the time from one detent to the next. */
	uint16_t share;
	/** But never less, nor more, in ms. The least is what it takes at the end of a turn. */
	uint16_t least, most;
};

/** A position and where it goes. The owner may read pos, target and running; the rest is kept. */
struct gui_follow {
	/** Where it is and where it goes, in 1/256 of the owner's unit. */
	int32_t pos, target;
	/** Its speed, in 1/65536 of the owner's unit a ms. */
	int32_t speed;
	/** The time it has got to, that of the last contacts, and that the detent began at. */
	uint32_t last, contact, detent;
	/** From one detent to the next, in ms, as the turn has them; 0 before a turn. */
	uint16_t period;
	/** The contacts since the detent began, and which way the turn goes, 1 or -1. */
	uint8_t contacts;
	int8_t way;
	/** It has not arrived. */
	bool running;
};

/**
 * @brief Put it somewhere, at rest.
 *
 * @param f   The position.
 * @param pos Where, in 1/256 of the owner's unit.
 */
void gui_follow_set(struct gui_follow *f, int32_t pos);

/**
 * @brief The crown turned: go on to another place.
 *
 * @param f      The position.
 * @param target Where the crown has got to, in 1/256 of the owner's unit.
 * @param phases The contacts of this turn, signed, a quarter of a detent each; not 0.
 * @param now    The time.
 */
void gui_follow_turn(struct gui_follow *f, int32_t target, int phases, uint32_t now);

/**
 * @brief Go to a place without a turn, as to the nearest option or back from past an end.
 *
 * It goes there from where it is, at the speed it has, as at the end of a turn.
 *
 * @param f      The position.
 * @param target Where, in 1/256 of the owner's unit.
 * @param now    The time.
 */
void gui_follow_aim(struct gui_follow *f, int32_t target, uint32_t now);

/**
 * @brief Tell whether a turn goes on, which is until its next detent is overdue.
 *
 * What a turn holds away from its place, past an end or between two items, goes back once this is
 * false. The first detent of a turn is taken for one of a quick turn, so a slow turn ends once
 * then; what is only dear to give up waits for GUI_FOLLOW_OVER_MS.
 *
 * @param f   The position.
 * @param now The time.
 * @return True while the next detent may still come; false after gui_follow_set() and
 *         gui_follow_aim().
 */
bool gui_follow_turning(const struct gui_follow *f, uint32_t now);

/**
 * @brief Move on to a time, in steps of 4 ms, whatever the calls' own spacing.
 *
 * After a gap of more than 512 ms it is at its target at once.
 *
 * @param f    The position.
 * @param pace How closely it follows; the same one for a whole turn.
 * @param now  The time.
 * @return True while it still moves.
 */
bool gui_follow_step(struct gui_follow *f, const struct gui_follow_pace *pace, uint32_t now);

/**
 * @brief Tell where it will be, at the speed it has.
 *
 * For what has to begin before it is seen, such as a pulse of a motor that takes time to start.
 *
 * @param f  The position.
 * @param ms How far ahead.
 * @return The position then, in 1/256 of the owner's unit, no further than its target.
 */
int32_t gui_follow_ahead(const struct gui_follow *f, unsigned ms);

#ifdef __cplusplus
}
#endif

#endif /* GUI_FOLLOW_H */
