/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The app manager: the apps, and which one is in front.
 *
 * All calls run on the GUI thread. Enumeration does not start threads.
 * The manager owns runtime handles, tracks one foreground and admits
 * opted-in background instances up to a fixed limit. No call waits for
 * the reaper. A reclaiming row cannot be reactivated until collected.
 *
 * A system surface (struct apps_system) has a row but never a runtime handle. It is ready at
 * once for am_hint() and am_prepare(), its enter is called when it becomes the foreground and
 * its leave when the foreground moves away, and it is never trimmed, reclaimed or collected
 * (docs/architecture/system-surfaces.md).
 *
 * A destination that waits for the connected phone is held: it is the foreground, and nothing of it
 * runs until am_activate() (docs/architecture/phone-features.md).
 */
#ifndef WM_APP_MANAGER_H
#define WM_APP_MANAGER_H

#include "apps/apps.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** An app's row, which only the app manager changes. */
struct am_app;

/** Where an app is. */
enum am_state {
	/** Not started, or ended. */
	AM_NOT_RUNNING,
	/** The foreground app: its thread runs. */
	AM_FOREGROUND,
	/** Started, and suspended. */
	AM_SUSPENDED,
	AM_REGISTERED = AM_NOT_RUNNING,
	AM_PREPARING = 3,
	AM_STARTING,
	AM_BACKGROUND,
	AM_RECLAIMING,
	AM_FAILED,
	/** In front without running, after am_hold(). */
	AM_HELD,
};

/**
 * @brief Make the app table, a row per app; once.
 *
 * @param apps The apps' descriptions, n of them, kept by the caller for good.
 * @param n    How many; 0 for a watch with its face alone.
 * @retval 0  Done.
 * @retval -1 @p apps is NULL, out of memory, apps_register() refuses the table, or it was called
 *            already.
 */
int am_init(const struct apps_desc *const *apps, size_t n);

/**
 * @brief Find an app by its name.
 *
 * @param name Its name.
 * @return Its row, or NULL if there is no such app.
 */
const struct am_app *am_find(const char *name);

/**
 * @brief Tell an app's description.
 *
 * @param a Its row.
 * @return The description, or NULL if @p a is NULL.
 */
const struct apps_desc *am_desc(const struct am_app *a);

/**
 * @brief Tell where an app is, as its thread is.
 *
 * @param a Its row.
 * @return Where it is; #AM_NOT_RUNNING if @p a is NULL.
 */
enum am_state am_state(const struct am_app *a);

/**
 * @brief Start an app: make its thread, in its own memory, and start it.
 *
 * Unless it is the foreground app, it is suspended at once. One started already is left as it
 * is. Restartable apps may be started again after collection. A system surface has no thread:
 * nothing happens.
 *
 * @param a Its row.
 * @retval 0  The app is started, or @p a is a system surface.
 * @retval -1 @p a is NULL or #AM_HELD, the app ended, or it could not be started.
 */
int am_start(const struct am_app *a);

/**
 * @brief Note that an app is about to be prepared, before am_prepare() does it.
 *
 * It only shows in am_state(), as #AM_PREPARING; am_cancel() takes it back.
 *
 * @param app Its row. Only an app that is #AM_REGISTERED and not #APP_UNAVAILABLE is noted, never
 *            a system surface; ignored if NULL.
 */
void am_hint(const struct am_app *app);

/**
 * @brief Reserve what an app needs to run, its thread included, without starting it.
 *
 * It never waits. When memory is short, it ends the suspended #APP_RESTARTABLE app that was longest
 * out of use, and is to be called again until that is reclaimed. am_cancel() gives the place back.
 *
 * @param app Its row.
 * @retval 1  Ready for am_start() or am_activate(), or started already. A system surface reserves
 *            nothing and is ready at once.
 * @retval 0  Waiting for memory, or for the app's own last run, to be reclaimed: call it again in a
 *            later turn.
 * @retval -1 @p app is NULL or #APP_UNAVAILABLE, it ended by itself and is not #APP_RESTARTABLE, or
 *            there is no memory and no app to end for it.
 */
int am_prepare(const struct am_app *app);

/**
 * @brief Give back what am_prepare() reserved, or am_hint() noted, for an app not started.
 *
 * @param app Its row; ignored if NULL or started, as for a system surface.
 */
void am_cancel(const struct am_app *app);

/**
 * @brief End suspended #APP_RESTARTABLE apps, the longest out of use first.
 *
 * They are ending when it returns; am_collect() reclaims them.
 *
 * @param keep How many of them may stay.
 */
void am_trim(size_t keep);

/**
 * @brief Tell, once, that an app was ended as memory was short.
 *
 * Ending those over CONFIG_JANUS_SUSPENDED_APPS, the normal rotation, does not count.
 *
 * @return True if one was since the last call: other caches had better go too.
 */
bool am_take_pressure_eviction(void);

/**
 * @brief Reclaim the apps that have ended, without waiting for any.
 *
 * One that was told to end can be started again; one that ended by itself is #AM_FAILED.
 *
 * @return The foreground app if it has just ended, and there is none now; NULL otherwise.
 */
const struct am_app *am_collect(void);

/** The rows counted by where they are, and what has happened since the boot. */
struct am_stats {
	/** All rows. System surfaces count here and in system only. */
	size_t registered;
	/** Apps with a thread, whatever its state, one ended and not yet reclaimed included. */
	size_t resident;
	/** Apps running behind the foreground, suspended ones, and those ending. */
	size_t background, suspended, reclaiming;
	/** The system surfaces. */
	size_t system;
	/** Threads started, and starts or reservations that failed. */
	unsigned starts, failures;
	/** Apps reclaimed after they were told to end, and after they ended by themselves. */
	unsigned reclaimed, unexpected;
};

/**
 * @brief Read the app manager's counters.
 *
 * @param out Set to them; not NULL.
 */
void am_stats(struct am_stats *out);

/**
 * @brief Make an app the foreground app, and start it if it is not.
 *
 * It starts directly in front. NULL returns to the system. A system surface enters instead; when
 * its enter refuses, this fails and the foreground stays. Otherwise as am_set_foreground().
 *
 * @param a Its row; or NULL, for none.
 * @retval 0  @p a is the foreground app, or there is none if it is NULL.
 * @retval -1 It is not ready (am_prepare()), or it could not be started or resumed, or its surface
 *            refused: the foreground stays as it was.
 */
int am_activate(const struct am_app *a);

/**
 * @brief Make an app the foreground app, or have none.
 *
 * It is resumed, then the foreground app before it is suspended. Nothing happens if it is the
 * foreground app already. With NULL, the foreground app before is suspended and there is none.
 * A system surface enters instead of resuming, and one that was the foreground leaves instead of
 * being suspended: one enter and one leave per period in front.
 *
 * @param a Its row, the app being started; or NULL, for none.
 * @retval 0  @p a is the foreground app, or there is none if it is NULL.
 * @retval -1 @p a is not started, it could not be resumed, or its surface refused to enter.
 */
int am_set_foreground(const struct am_app *a);

/**
 * @brief Put an app in front without running any of it, until am_activate() does.
 *
 * It is the foreground for everybody who asks, #AM_HELD and not ended. An application that runs is
 * suspended, #APP_BACKGROUND or not, and one that was never started stays so; a system surface
 * that is in front leaves, and none enters. The foreground before it goes as for
 * am_set_foreground(). am_prepare() may reserve its place meanwhile, which is given back if the
 * foreground moves away first. It is not ended to make room for others.
 *
 * @param a Its row.
 * @retval 0  @p a is held in front.
 * @retval -1 @p a is NULL or #APP_UNAVAILABLE, or it ended by itself and is not #APP_RESTARTABLE:
 *            the foreground stays as it was.
 */
int am_hold(const struct am_app *a);

/**
 * @brief Tell which app is the foreground app, running or held.
 *
 * @return Its row, or NULL while there is none.
 */
const struct am_app *am_foreground(void);

#ifdef __cplusplus
}
#endif

#endif /* WM_APP_MANAGER_H */
