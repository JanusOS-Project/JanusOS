/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Gestures: a finger dragging across the screen moves a transition; one held still is a
 *        hold.
 *
 * The touch input is read here before LVGL gets it. A press that moves far enough is a drag; its
 * receiver is asked once, as it starts, for a transition to follow it. If it gives one, the
 * press is the gesture's from then on: LVGL gets no click, no scroll and no long press of it.
 * If not, the press stays LVGL's, as does every press that moves too little to be a drag. A list
 * scrolls and a widget that follows the finger does so.
 *
 * A fingertip rolls as it presses, so a drag may still have been meant as a tap (gesture_taps()):
 * a press that never went CONFIG_JANUS_GESTURE_TAP_PX from where it began, and was short if it
 * became a drag. Whatever has followed the finger goes back or stays where it is, and the widget it
 * went down on is tapped: it hears of a press and a release of their own, after the end of the
 * first press. Any other press that has moved is no tap: its widget gets no click and is not
 * checked, only LV_EVENT_INDEV_RESET as the finger lets go, and unless it is one that holds a value
 * (lv_obj_is_editable()) it loses its pressed look. Nor does it get a long press, once it has
 * become a drag.
 *
 * LVGL gets a press that falls beside what takes one as a press on that (gui/target.h). The points
 * a receiver gets are the finger's own.
 *
 * A press that has not moved far enough to be a drag CONFIG_JANUS_GESTURE_HOLD_MS after it
 * started is a hold: the receiver is asked once whether it takes it. If it does, the press is
 * the gesture's from then on, as a drag's; if not, it stays LVGL's, and may still become a drag.
 * All of it on the gui thread.
 */
#ifndef GUI_GESTURE_H
#define GUI_GESTURE_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Which way the finger moves, or that it is held still. */
enum gesture_dir {
	GESTURE_LEFT,
	GESTURE_RIGHT,
	GESTURE_UP,
	GESTURE_DOWN,
	/** Held still: CONFIG_JANUS_GESTURE_HOLD_MS without moving far enough to be a drag. */
	GESTURE_HOLD,
	/** A finger goes down: whether a drag away from an edge could be taken. */
	GESTURE_PRESS,
	/** No drag comes any more of a #GESTURE_PRESS that was taken. The answer is not used. */
	GESTURE_GONE,
};

/**
 * Which edge a drag starts from: within CONFIG_JANUS_GESTURE_EDGE_PX of the edge it moves away
 * from, the left one for a drag to the right and so on.
 */
enum gesture_edge {
	GESTURE_EDGE_NONE,
	GESTURE_EDGE_LEFT,
	GESTURE_EDGE_RIGHT,
	GESTURE_EDGE_TOP,
	GESTURE_EDGE_BOTTOM,
};

/** A drag, as it starts, a hold, or a press at an edge. */
struct gesture {
	/**
	 * Which way it goes, by the larger of its moves across and down; it does not change.
	 * #GESTURE_HOLD for a hold.
	 */
	enum gesture_dir dir;
	/**
	 * Which edge it starts from; #GESTURE_EDGE_NONE for a hold. For a #GESTURE_PRESS the one
	 * that is asked about, however far away.
	 */
	enum gesture_edge edge;
	/**
	 * How far from the edge it moves away from it started, in px, from any edge or none: a
	 * receiver may take a finger that came over the rim and was seen late only.
	 */
	int32_t in;
	/** Where the finger pressed. */
	lv_point_t start;
	/** The receiver answered #GESTURE_LATER for this drag, and is asked again. */
	bool again;
	/**
	 * The finger has moved by CONFIG_JANUS_GESTURE_FOLLOW_PX only and may still tap. What the
	 * receiver has ready moves with it, and goes back if it does. With anything but a
	 * transition for an answer the receiver is asked again once it is a drag.
	 */
	bool trial;
};

struct tr_run;

/**
 * What a receiver returns to take a press without a transition to follow it: a hold it acts on,
 * or a drag it wants for nothing. The press is the gesture's until the finger lets go.
 */
#define GESTURE_TAKEN ((struct tr_run *)1)

/**
 * What a receiver returns for a drag it follows, but has no transition for yet, as while the page
 * that is to come in is still being built. The press is the gesture's, as with #GESTURE_TAKEN, and
 * the receiver is asked again at each point the finger makes, the one it lets go at included,
 * and by gesture_retry(), until it returns something else. A transition it gives by then starts
 * where it is and gets to the finger within CONFIG_JANUS_GESTURE_CATCH_MS, to follow it from there
 * as any other. A drag let go of meanwhile, so that it was to go all the way, still gets its
 * transition, which slides by itself, if it comes within half a second and before the next press.
 */
#define GESTURE_LATER ((struct tr_run *)2)

/**
 * What a receiver returns for a #GESTURE_PRESS, as #GESTURE_TAKEN, if it takes a drag away from
 * that edge also of a finger that goes up to twice as far aside: one that comes over the rim of the
 * glass seldom goes straight. Nothing else then gets a drag that way.
 */
#define GESTURE_SLANTED ((struct tr_run *)3)

/**
 * @brief Asked once as a drag starts, unless it answers #GESTURE_LATER, before that whether it can
 *        move something on trial, once as a press becomes a hold, and as a finger goes down near an
 *        edge, for which what the drag would move can be made ready until told that it is over.
 *
 * @param g The drag, the hold or the press.
 * @return For a drag, a transition to follow it, started with #TR_DRAG, which the gesture moves
 *         with the finger and lets go when it does. #GESTURE_TAKEN to take the press without
 *         one, as for a hold; #GESTURE_LATER to be asked again. NULL leaves the press to LVGL
 *         and to the widget that uses the movement; a drag clicks nothing. For #GESTURE_PRESS,
 *         which comes for each of the four edges until one is taken, #GESTURE_TAKEN or
 *         #GESTURE_SLANTED if a drag from there (struct gesture, edge and in) could be the
 *         receiver's: the widget under the finger then waits up to
 *         CONFIG_JANUS_GESTURE_EDGE_WAIT_MS for the press, and #GESTURE_GONE follows once: as the
 *         finger lets go, its hold is taken, or its press ends otherwise; for a drag let go of that
 *         still waits (#GESTURE_LATER), once that is over.
 */
typedef struct tr_run *(*gesture_begin_cb)(const struct gesture *g);

/**
 * @brief Have a slide that runs by itself settled before the next press is routed.
 *
 * A press during the slide then finds the page the slide leads to, and its layer, while the
 * pictures of the slide go the rest of the way (tr_settle()). Only the last slide is remembered;
 * the one a drag ends in is without this call.
 *
 * @param run The transition; nothing happens if it is over by then, or NULL.
 */
void gesture_finish_on_press(struct tr_run *run);

/**
 * @brief End the press under way, when a layer appears that it is not for.
 *
 * A drag that follows the finger goes back at once, and LVGL ignores the finger until it lets go.
 * Nothing happens if no finger is down.
 */
void gesture_cancel_contact(void);

/**
 * @brief Tell of the screen's light, which decides whose the contacts on the glass are.
 *
 * As it goes dark the press under way ends, as with gesture_cancel_contact(). A contact that was
 * there before the screen was lit is nobody's until it lifts: LVGL and the receiver hear nothing
 * of it, and it is no use of the watch. Without this call the screen counts as lit.
 *
 * @param lit Whether the screen is on.
 */
void gesture_screen(bool lit);

/**
 * @brief Tell whether the contact on the glass uses the watch.
 *
 * It does as it goes down, as it moves the drag distance on from where it last did, and for
 * CONFIG_JANUS_GESTURE_REST_MS after either. One that lies there for longer is no finger that wants
 * something, nor is one that has been there for a minute. What it has pressed stays pressed.
 *
 * @return False also without a contact, and for one that is nobody's (gesture_screen()).
 */
bool gesture_busy(void);

/**
 * @brief Tell whether a finger is down, by its last point read, whoever has the press.
 *
 * @return Also true while LVGL has not been told of the press.
 */
bool gesture_down(void);

/**
 * @brief Tell whether the press has moved past the drag distance.
 *
 * Once it has, it stays so until the next press, wherever the finger goes: also while the widget
 * hears of the release.
 *
 * @return Whether the press under way, or the last one, has moved
 *         CONFIG_JANUS_GESTURE_SLOP_PX or more.
 */
bool gesture_moved(void);

/**
 * @brief Tell whether the press taps if the finger lets go now, or, for the last one, tapped.
 *
 * For a widget that follows the finger itself. It counts for the event of the release, too.
 *
 * @return Whether it never was CONFIG_JANUS_GESTURE_TAP_PX from where it began, is no hold that was
 *         taken, and, if it moved CONFIG_JANUS_GESTURE_SLOP_PX, was shorter than
 *         CONFIG_JANUS_GESTURE_HOLD_MS.
 */
bool gesture_taps(void);

/**
 * @brief Tell that a transition a receiver had to answer #GESTURE_LATER for is there now.
 *
 * The receiver is asked again at once if the drag still waits for it; nothing happens otherwise.
 * For the receiver's own turn of the gui thread, not from within its answer.
 */
void gesture_retry(void);

/**
 * @brief Read the touch input, to give drags to a receiver.
 *
 * The input is the first pointer input device there is. There is one receiver.
 *
 * @param begin The receiver.
 * @retval 0  Done.
 * @retval 1  There is no pointer input device, so there will be no drags: @p begin is not kept.
 * @retval -1 @p begin is NULL, or there is a receiver already.
 */
int gesture_init(gesture_begin_cb begin);

/**
 * @brief Have a hold that may be coming announced, to prepare what it opens.
 *
 * The callback gets true once a finger has been held still for a quarter of
 * CONFIG_JANUS_GESTURE_HOLD_MS, and false when it moves off, lets go, or the hold has been given to
 * the receiver, taken or not. It is called while the input is read, and is to return soon.
 *
 * @param callback The callback, in place of the one before; NULL for none.
 */
void gesture_hold_hint(void (*callback)(bool active));

#ifdef __cplusplus
}
#endif

#endif /* GUI_GESTURE_H */
