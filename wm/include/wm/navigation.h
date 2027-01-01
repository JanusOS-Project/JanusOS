/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Navigation: launching an app over the root, and the menu that covers the root.
 *
 * A visit is a launch without the menu, which navigation owns itself: nav_visit(). Any other launch
 * is a transaction. nav_prepare() or nav_predict() opens it and builds the app's home
 * page out of sight, nav_commit() puts the app in front, and nav_cancel() before that or
 * nav_leave() after it ends it. There is one at a time. The menu's own state is apart from it:
 * the menu enters, a launch from it commits and leaves, and the menu exits. All of it on the gui
 * thread.
 *
 * A destination that needs a feature of the connected phone is launched like any other. While it
 * has to wait for the phone its box has a line of the system's for the user and nothing of it runs.
 * nav_follow() changes that when the phone comes or goes (docs/architecture/phone-features.md).
 */
#ifndef WM_NAVIGATION_H
#define WM_NAVIGATION_H

#include "lvgl.h"
#include <stdint.h>

struct root_entry;

/**
 * @brief Check the root's strip and show it, its page at @p center in the middle; once.
 *
 * The strip's pages follow the language from then on, and a crown press on a nested page goes to
 * nav_menu_back().
 *
 * @param strip  The places, @p count of them, kept by the caller for good.
 * @param count  How many.
 * @param center The place to start at.
 * @retval 0  The root is shown.
 * @retval -1 @p strip is NULL or @p center past its end, a place does not name exactly one of an
 *            app and a system page, its app is unknown or has no page for the root, or
 *            root_attach() failed: nothing is shown.
 */
int nav_start(const struct root_entry *strip, size_t count, size_t center);

/**
 * A launch, owned by whoever opened it until nav_cancel() or nav_leave(). 0 is none. No two
 * launches have the same one, so a late callback of a launch that is over changes nothing.
 */
typedef uint64_t nav_token_t;

/**
 * @brief Open a launch, its page built at once.
 *
 * The page is the app's home page, hidden: the one the strip has already, if it is of the language
 * in use, or a new one. The foreground stays as it is, and the app is not started.
 *
 * @param name The app's name.
 * @return The launch, or 0 if one is open already, a page is open over another, the root slides,
 *         there is no such app, it has no home page, or the page does not build.
 */
nav_token_t nav_prepare(const char *name);

/**
 * @brief Open a launch the user may be about to ask for, its page built in steps.
 *
 * As nav_prepare(), but nav_continue() builds the page and nav_host() is NULL until that is done.
 * It holds the page and a place for the app, never the foreground.
 *
 * @param name The app's name.
 * @return The launch, or 0 as for nav_prepare(), a page that cannot be requested included.
 */
nav_token_t nav_predict(const char *name);

/**
 * @brief Take a launch one step on: its page first, then the app's place in memory (am_prepare()).
 *
 * @param token The launch.
 * @retval 1  Its page is built and its app admitted: nav_commit() may follow.
 * @retval 0  Not yet: call it again in a later turn of the gui.
 * @retval -1 @p token is not the launch open, or is committed, or its page or its app failed. The
 *            launch stays open, for its owner to cancel.
 */
int nav_continue(nav_token_t token);

/**
 * @brief Tell the box of a launch's home page, for a transition or a capture.
 *
 * @param token The launch.
 * @return Its box, valid until the launch ends; NULL while the page is not complete or if @p token
 *         is not the launch open.
 */
lv_obj_t *nav_host(nav_token_t token);

/**
 * @brief Tell whether a launched app is what the user sees, on its home page or on one over it.
 *
 * @param token The launch.
 * @return True if it is committed and no other layer covers it.
 */
bool nav_on_top(nav_token_t token);

/**
 * @brief Tell the box of the home page an app has built already, which a launch would take.
 *
 * It opens no launch, builds nothing and leaves the app alone: what a menu at rest may look at.
 *
 * @param name The app's name.
 * @return Its box, whoever has the page and valid for as long; NULL if there is none in the
 *         language in use, or while a launch is open.
 */
lv_obj_t *nav_resident_host(const char *name);

/**
 * @brief Tell the box of the page a launched app shows, to close the app from there.
 *
 * It settles the pages first: a slide of a nested page is finished, and a page about to open is
 * given up (pm_settle()).
 *
 * @param token The launch.
 * @return The box of the nested page on top, or of the home page without one; NULL unless
 *         nav_on_top().
 */
lv_obj_t *nav_capture_host(nav_token_t token);

/**
 * @brief Put a launch's app in front: started or resumed, its page shown over the root's.
 *
 * @param token The launch.
 * @retval 0  Its app is the foreground app and its layer is on top. nav_leave() ends it now.
 * @retval -1 @p token is not the launch open or is committed already, its page is not complete, a
 *            page is open over another, no layer may be pushed, or the app does not run. The
 *            launch stays open, for its owner to cancel.
 */
int nav_commit(nav_token_t token);

/**
 * @brief End a launch that is not committed: its page and its app's place in memory are let go.
 *
 * @param token The launch; ignored if it is 0, over or committed.
 */
void nav_cancel(nav_token_t token);

/**
 * @brief End a committed launch: the app that was in front before is again, or none.
 *
 * A transition on the launched page is finished first, the pages open over it are closed, and the
 * root's page is shown again.
 *
 * @param token The launch.
 * @retval 0  Done; @p token is over.
 * @retval -1 @p token is not a committed launch, or the app before cannot come back. The launched
 *            app stays in front then.
 */
int nav_leave(nav_token_t token);

/**
 * @brief Tell whether the menu is entered, be a launched app over it or not.
 *
 * @return True from nav_menu_enter() to nav_menu_exit().
 */
bool nav_menu_entered(void);

/**
 * @brief Tell whether the menu can go to the watch face with nav_menu_home().
 *
 * @return True while the menu is entered and the strip has the watch face.
 */
bool nav_menu_has_face(void);

/**
 * @brief Tell the box of the watch face's page, for the menu to preview.
 *
 * The strip does not move for it: there is a box only while the face is the strip's middle page or
 * next to it.
 *
 * @return The box, the root's own and valid until the strip moves; NULL without one, outside the
 *         menu or while a launch is open.
 */
lv_obj_t *nav_menu_face_host(void);

/**
 * @brief Move the strip to the watch face under the menu, for nav_menu_exit() to go there.
 *
 * @retval 0  The face is in the middle, and no app returns with nav_menu_exit().
 * @retval -1 Outside the menu, while a launch is open, without a face in the strip, or its page
 *            does not build: the strip stays where it is.
 */
int nav_menu_home(void);

/**
 * @brief Enter the menu: no app is in front, nested pages are closed and the strip is paused.
 *
 * A slide of the strip is finished first. The menu pushes its layer itself, and the root's page
 * stays visible until nav_menu_expose() hides it.
 *
 * @retval 0  Entered.
 * @retval -1 It is entered already, a launch is open, the root has no page, or it slides still.
 */
int nav_menu_enter(void);

/**
 * @brief Show or hide the root's page under the menu, hidden so as not to be drawn once the menu
 *        covers it all.
 *
 * Nothing happens outside the menu and while a launch is open.
 *
 * @param show Whether the page is to be drawn.
 */
void nav_menu_expose(bool show);

/**
 * @brief Exit the menu: the root's page is shown and the app in front before the menu is again.
 *
 * After nav_menu_home() that is the watch face, and no app.
 *
 * @retval 0  Exited.
 * @retval -1 Outside the menu, while a launch is open, or the app cannot come back, as when it has
 *            ended meanwhile: the menu stays entered.
 */
int nav_menu_exit(void);

/**
 * @brief What the menu does for others: with a crown press, for the layers that route one to it,
 * open from the root or back from a launched app or a nested page; and to launch an app.
 *
 * The menu's owner registers it once at start; before that, or when an op leaves the event, the
 * first two are false.
 */
struct nav_menu_ops {
	bool (*open)(void);
	bool (*back)(void);
	/** nav_menu_launch(). */
	int (*launch)(const char *name);
};

/**
 * @brief Set the menu's answers.
 *
 * @param ops The answers, kept until the next call; NULL for no menu.
 */
void nav_menu_register(const struct nav_menu_ops *ops);

struct gesture;
struct tr_run;

/** What a finger draws up over the watch face from the lower edge of the screen. */
struct nav_rise_ops {
	/**
	 * A finger is down there, with the face in the middle, @p down: what the drag would bring
	 * up can be made ready, unseen. Then false, once, as that is over, whatever came of it.
	 */
	void (*ready)(bool down);
	/** The drag, as for struct layer_rule's begin. It may come without a ready before it. */
	struct tr_run *(*begin)(const struct gesture *g);
};

/**
 * @brief Set what a drag up from the lower edge of the watch face brings.
 *
 * Nothing does on any other page of the strip, nor with anything over it.
 *
 * @param ops What it does, kept for good.
 */
void nav_rise_register(const struct nav_rise_ops *ops);

/**
 * @brief Open the menu from the root.
 *
 * @return True if the menu took it, false when it stays where it is or there is none.
 */
bool nav_menu_open(void);

/**
 * @brief Return from a launched app or a nested page to the menu.
 *
 * @return True if the menu took it, false when there is none.
 */
bool nav_menu_back(void);

/**
 * @brief Launch an app from the menu without a motion, behind something that covers the screen.
 *
 * As if it had been opened from its icon: a crown press on it goes back to the menu, which has that
 * icon in the middle then. The menu is opened for it, and another app that is launched is left. One
 * that is launched already stays as it is, with the pages open over it. A launch that comes to
 * nothing leaves all as it was: the menu open or closed, and what was launched in front. But that
 * one starts anew, on its own page: have the page of the other built before with nav_ahead(), so
 * that nothing is left to go wrong.
 *
 * @param name The app's name, the same one until the launch is over; NULL to give it up.
 * @retval 1  It is in front.
 * @retval 0  Not yet: call it again in a later turn of the gui.
 * @retval -1 There is no menu or no such app in it, or it cannot be opened.
 */
int nav_menu_launch(const char *name);

/**
 * @brief Build an app's page ahead, a step at a time, for a launch that then finds it there.
 *
 * It takes as long as its files, and the user sees nothing of it: what is on the screen stays, and
 * so does an app that is launched. One page at a time; for another app the one before goes.
 *
 * @param name The app's name.
 * @retval 1  A launch of it has nothing to wait for. The page is kept until nav_ahead_end().
 * @retval 0  Not yet: call it again in a later turn of the gui.
 * @retval -1 There is no such app, or its page cannot be built. Nothing is kept.
 */
int nav_ahead(const char *name);

/** @brief Let go of the page of nav_ahead(). A launch that has it keeps it. */
void nav_ahead_end(void);

/**
 * @brief Have a destination ready, as a finger is on what may ask for it.
 *
 * Its page is built in steps, as for nav_predict(). Nothing of it is seen, the destination is not
 * started, and the finger may swipe the strip as ever. Whatever comes before nav_visit() gives it
 * back.
 *
 * @param name The destination's name; NULL once the finger has gone without a tap.
 */
void nav_visit_expect(const char *name);

/**
 * @brief Visit a destination from the root's page: it slides in over that, and is left to it.
 *
 * It is a launch without the menu. A crown press goes back, also from a page opened over the
 * destination's own, and so does a finger from the left edge on its own page. It starts before the
 * slide, so that the picture that slides in has what it shows at first.
 *
 * @param name The destination's name.
 * @retval 0  It is on its way. What goes wrong from here on is logged, and the root's page stays.
 * @retval -1 The menu, another launch, a page over another or a modal layer is there, the strip
 *            slides, or there is no such destination that can be opened.
 */
int nav_visit(const char *name);

/**
 * @brief Tell whether a launch is open, committed or not.
 *
 * @return True from nav_prepare() or nav_predict() until nav_cancel() or nav_leave(): so also for
 *         as long as a launched app is in front, and during a visit.
 */
bool nav_busy(void);

/**
 * @brief Have a launched destination go on, or wait, by what the connected phone can do.
 *
 * What its box is to have next is built out of sight in later turns of the gui, and takes the box
 * in one turn once nothing moves and no finger is down. Nothing happens for a destination without
 * needs, or without a launch. Call it regularly, outside input callbacks, but not while a picture
 * of the launched page is taken or moves.
 */
void nav_follow(void);

/**
 * @brief Collect the apps that have ended, and see to the one that was in front.
 *
 * Call it regularly, outside input callbacks. When the app of the root's middle page has ended,
 * the strip goes to the watch face by itself.
 *
 * @return True while a launched app has ended with its page still on top, or while nav_follow()
 *         could not change it: the launch's owner is to dismiss it, as a crown press on it does.
 */
bool nav_poll(void);

#endif
