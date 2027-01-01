/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief One number on its way to a target, which may change its mind: a position, a progress.
 *
 * It starts from where it is at the speed it has and arrives at rest, so that an animation can be
 * turned round, or taken over from a finger, without a jump. LVGL's animations drive it. All of it
 * on the gui thread.
 */
#ifndef GUI_MOTION_H
#define GUI_MOTION_H
#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Told the value at each frame of a motion.
 *
 * @param owner The one gui_motion_to() was given.
 * @param value The value now.
 * @param final True for the last call, with the target: that one may free the owner, the motion
 *              with it, or start another motion.
 */
typedef void (*gui_motion_frame_fn)(void *owner, int32_t value, bool final);

/**
 * A motion, embedded by its owner and initialized to zero. It must be stopped before its memory
 * goes. The owner may read value, target, velocity and active, and lower velocity before it calls
 * gui_motion_to(); the rest is the motion's own.
 */
struct gui_motion {
	/** Where it is and where it goes, in the owner's units, and its speed in units a second. */
	int32_t value, target, velocity;
	/** The curve it is on: where it started, and its speed there over the whole duration. */
	int32_t start, tangent;
	/** How long the curve takes, in ms. */
	uint32_t duration;
	/** What gui_motion_to() was given. */
	void *owner;
	gui_motion_frame_fn frame;
	/** Whether it is under way, and whether it lets other work go first. */
	bool active, calm;
};

/**
 * @brief Put a motion somewhere at once, as after a finger moved it; it stops.
 *
 * The frame callback is not called.
 *
 * @param m        The motion.
 * @param value    Where it is, and its target too.
 * @param velocity The speed the next gui_motion_to() starts at, in units a second.
 */
void gui_motion_set(struct gui_motion *m, int32_t value, int32_t velocity);

/**
 * @brief Go to a target from where the motion is, at the speed it has.
 *
 * One under way is turned to the new target, without a last call for the old one. A speed that
 * would take it far past the target is limited. If it is there already, @p ms is 0 or memory runs
 * out, the last call comes at once, before this returns.
 *
 * @param m      The motion.
 * @param target Where it goes.
 * @param ms     How long it takes.
 * @param frame  Told each value on the way, and last the target; not NULL.
 * @param owner  For @p frame.
 */
void gui_motion_to(struct gui_motion *m, int32_t target, uint32_t ms, gui_motion_frame_fn frame,
		   void *owner);

/**
 * @brief Step a motion its owner works out itself, such as a spring or a coast, until it is
 * stopped.
 *
 * Only gui_motion_stop() and gui_motion_set() end it, without a last call. Its value, target and
 * velocity stay as they are. One under way is taken over, without a last call for its target.
 *
 * @param m     The motion.
 * @param frame Told the time as each frame begins, lv_tick_get() in ms; not NULL.
 * @param owner For @p frame.
 * @return False if memory ran out: the motion is not under way, and @p frame is not called.
 */
bool gui_motion_run(struct gui_motion *m, gui_motion_frame_fn frame, void *owner);

/**
 * @brief Say that a motion which is under way moves so slowly that a late frame shows nowhere, or
 * no longer.
 *
 * It goes on, frame by frame. But it does not count as one in gui_motion_busy() meanwhile, so that
 * work which waits for the gui to be at rest gets its turn, for a motion that goes on for minutes.
 *
 * @param m    The motion; nothing happens if it is not under way. The next one starts without.
 * @param calm Whether it is that slow.
 */
void gui_motion_calm(struct gui_motion *m, bool calm);

/**
 * @brief Have all motions stand still where they are, for the moment before something covers them.
 *
 * What is made ready to come over a page has to draw it, and would draw it again after each frame
 * of a motion on it. None gets a frame meanwhile but the last one, if its time is over, and none
 * counts in gui_motion_busy(). The text of a Marquee stands with them. The clock goes on: let go,
 * each is where it would have been. So this is for some tens of ms, and whoever asks for it lets go
 * whatever comes of it.
 *
 * @param hold Whether they are to stand still.
 */
void gui_motion_hold(bool hold);

/**
 * @brief Tell whether any motion of the gui is under way, for work that is to wait until none is.
 *
 * @return True if one is that is neither calm nor held, whoever owns it.
 */
bool gui_motion_busy(void);

/**
 * @brief Stop a motion where it is, without a last call; its value and speed stay.
 *
 * @param m The motion; nothing happens if it is not under way.
 */
void gui_motion_stop(struct gui_motion *m);

/**
 * @brief Take a motion to its target at once, with the last call before this returns.
 *
 * @param m The motion; nothing happens if it is not under way.
 */
void gui_motion_finish(struct gui_motion *m);
#endif
