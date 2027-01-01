/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The gui: its thread's main loop, and the executor its data arrives on.
 *
 * Everything here runs on the gui thread, the only thread that calls LVGL. Data for the gui
 * is published on other threads; the datacenter queues the callbacks on the gui's executor and
 * wakes the gui thread, which runs them between LVGL's timers.
 */
#ifndef GUI_GUI_H
#define GUI_GUI_H

#include "datacenter/datacenter.h"
#include "lvgl.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief One turn of the gui's main loop, without the sleep.
 *
 * For a caller that keeps its own time, such as a test or a script that drives the gui.
 *
 * @return Delay in ms until the next turn, or UINT32_MAX for an event-only wait.
 */
uint32_t gui_step(void);
/**
 * @brief Wake the GUI to sample a queued input event.
 * @param indev Input device, read only on the GUI thread.
 */
void gui_input_ready(lv_indev_t *indev);
/**
 * @brief Request a GUI turn without calling the renderer.
 */
void gui_wake(void);

/**
 * @brief Pause presentation between a successful blank and the next redraw.
 * @param dark Keep dispatching data without running visual timers or jobs.
 * GUI thread only. The port must call gui_wake() on physical wake events.
 */
void gui_set_dark(bool dark);

/**
 * @brief Queue one bounded step, replacing earlier work by this owner.
 *
 * Several steps share a turn of the loop as long as they fit before the next frame, a step's own
 * continuation among them, so a step should do one thing of at most 8 ms and queue the rest.
 * While something moves there is one step a turn, and one that waits for the file worker is not
 * asked again before that has had time to run.
 * @param step GUI callback that can requeue itself.
 * @param owner Stable non-null request identity passed to the callback.
 * @param visible Allow work related to visible content during transitions.
 * @return Zero on success or -1 for invalid arguments or a full queue.
 */
int gui_schedule(void (*step)(void *), void *owner, bool visible);
/**
 * @brief Queue a step for an idle GUI turn.
 * @param step Callback handling one bounded unit.
 * @param owner Stable request identity passed to the callback.
 * @return Zero on success or -1 if no step was queued.
 */
int gui_defer(void (*step)(void *), void *owner);
/**
 * @brief Remove queued work for an owner on the GUI thread.
 * @param owner Request identity used at submission.
 */
void gui_cancel(void *owner);
/**
 * @brief Check input pressure, active motion and frame deadlines.
 * @return True if discretionary work should yield.
 */
bool gui_frame_busy(void);
/**
 * @brief Whether a finger is on the screen.
 *
 * What it presses must not be deleted under it. On the gui thread.
 *
 * @return True while any pointer is pressed.
 */
bool gui_pressed(void);

/** An app's page, as the gui needs it: none of it is copied. */
struct gui_app_page {
	/** Its XML file, e.g. "S:apps/counter/main.xml". */
	const char *path;
	/** The app's name, which its topics' names start with, followed by a '/'. */
	const char *app;
	/**
	 * The app's state topics, ntopics of them. The page binds to their fields by their short
	 * names, without "<app>/": "main.count" for the field count of "counter/main". Only
	 * this page sees those names; the system's, "power/battery.percent", every page sees.
	 */
	const struct dc_topic *const *topics;
	size_t ntopics;
	/**
	 * The app's event topic, of struct rtm_event (runtime/abi.h), which the page's actions
	 * publish on; NULL if the app takes no events, and then the page may have none.
	 */
	const struct dc_topic *events;
};

/**
 * @brief Start the gui on a display.
 *
 * Call once, on the gui thread, after lv_init() and dc_init(), with the display made. Registers
 * drive S:, user resources over /sys. gui_sys_mounted() checks only the base volume. The
 * display's screen is black from here on, wherever no page covers it.
 *
 * @param disp The display the gui draws on.
 * @retval 0  The gui is ready.
 * @retval -1 Memory ran out, or the datacenter is not up.
 */
int gui_init(lv_display_t *disp);

/**
 * @brief Build an app's page.
 *
 * Stage the file first with gui_preload(). Build from that ready plan under @p parent.
 * A renderer warning,
 * an unknown element or a name that is not found, fails it. Its bindings are caught up with
 * the datacenter's values before it returns, so its first frame shows them. Several pages may
 * be built at a time, of one app or of several, each with its own bindings, but not two from
 * one file in one language: beside a page of the language before (gui_page_current()) its
 * successor may be built. On the gui thread.
 *
 * @param parent Where to build it.
 * @param p      The page; it must stay as it is until gui_page_delete().
 * @return The page's object, or NULL if @p parent or @p p is NULL, the file is built already in
 *         the language in use, or it does not load, and then nothing of it is left.
 */
lv_obj_t *gui_page_create(lv_obj_t *parent, const struct gui_app_page *p);

/**
 * @brief Advance a single staged app page under a hidden parent.
 * @param parent Host that owns the unfinished tree.
 * @param p Stable application page descriptor.
 * @param out Receives the finished tree only on success.
 * @return Zero for another turn, 1 on success or -1 after rollback.
 */
int gui_page_step(lv_obj_t *parent, const struct gui_app_page *p, lv_obj_t **out);
/**
 * @brief Roll back partial construction before disposing of its host.
 * @param p Descriptor of the page being built.
 */
void gui_page_cancel(const struct gui_app_page *p);

/**
 * @brief Delete a page gui_page_create() built, with all of it: its component and bindings.
 *
 * The app's other pages go on being updated. On the gui thread.
 *
 * @param page The object gui_page_create() returned; one it did not return is ignored.
 * @param p    What it was built from.
 */
void gui_page_delete(lv_obj_t *page, const struct gui_app_page *p);

/**
 * @brief Whether a page is of the language in use.
 *
 * A page's texts follow the language by themselves. Its fonts and line metrics stay those of the
 * language it was begun in: only building it again gives it the new language's. On the gui
 * thread.
 *
 * @param p What it is built from.
 * @return False if the page was begun in another language; true if it was not, or nothing is
 *         built from @p p.
 */
bool gui_page_current(const struct gui_app_page *p);

/**
 * @brief What gui_on_page_open() registers: a page asks for another one.
 *
 * Called on the gui thread when a widget with page="x" is clicked.
 *
 * @param from The widget clicked.
 * @param page x, the name of the page asked for; valid during the call only.
 */
typedef void (*gui_page_open_cb)(lv_obj_t *from, const char *page);

/**
 * @brief Register who opens the pages that pages ask for.
 *
 * The gui does not know what a page's name stands for: it only hands it, with the widget
 * clicked, to @p cb. One at a time; a later call replaces it, NULL drops it, and then a click
 * does nothing. On the gui thread.
 *
 * Use page="x" on the triggering widget. Use the page name local to
 * the current app. Keep it shorter than CONFIG_JANUS_APP_EVENT_NAME_MAX.
 *
 * @param cb The function, or NULL.
 */
void gui_on_page_open(gui_page_open_cb cb);

/**
 * @brief What gui_on_page_press() registers: a finger is on a widget that asks for a page.
 *
 * Called on the gui thread as a widget with page="x" is pressed, before anyone knows whether a
 * click comes of it, so that the page can be prepared meanwhile. It asks for nothing the user
 * would notice. The click, if it comes, goes to gui_page_open_cb as ever.
 *
 * @param from The widget pressed. It keeps LV_STATE_PRESSED for as long as a click may come of
 *             the press, and loses it as the finger begins to scroll.
 * @param page x, the name of the page, valid for as long as the widget; NULL once the press has
 *             ended without a click, or the widget goes.
 */
typedef void (*gui_page_press_cb)(lv_obj_t *from, const char *page);

/**
 * @brief Register who prepares the pages that a press may ask for.
 *
 * One at a time; a later call replaces it, and NULL drops it. On the gui thread.
 *
 * @param cb The function, or NULL.
 */
void gui_on_page_press(gui_page_press_cb cb);

/**
 * @brief What gui_on_page_close() registers: a control asks to close the page it is in.
 *
 * Called on the gui thread when a Button, Row or NavigationRow with close="true" is clicked,
 * after the actions the click publishes for that control (onTap) have been published.
 *
 * @param from The control clicked.
 */
typedef void (*gui_page_close_cb)(lv_obj_t *from);

/**
 * @brief Register who closes the pages that controls ask to close.
 *
 * As with gui_on_page_open(), the gui does not know which page the control is in or what is
 * under it: it hands the control to @p cb, which decides. One at a time; a later call replaces
 * it, NULL drops it, and then a click closes nothing. On the gui thread.
 *
 * @param cb The function, or NULL.
 */
void gui_on_page_close(gui_page_close_cb cb);

/**
 * @brief Run the gui's main loop, forever.
 *
 * Each turn calls @p poll, runs the callbacks pending on the gui's executor, then LVGL's
 * timers, and sleeps until LVGL is due again, at most @p max_sleep_ms and at least 1 ms, so
 * that threads below the gui get to run. Data published for the gui ends the sleep early.
 * While dark, ignore the polling cap and wait for explicit work or a wake key.
 *
 * @param poll         Called first on every turn, for input the port has to fetch; or NULL.
 * @param max_sleep_ms Longest sleep, for ports whose input does not wake the gui.
 */
void gui_run(void (*poll)(void), uint32_t max_sleep_ms);

/**
 * @brief Run a function once, after the next frame is drawn.
 *
 * The next frame is the display's next refresh: it draws what has changed by then, or nothing,
 * and the function runs as it ends, after any other added before. One added while they run waits
 * for the frame after. For work that is not to hold up a frame that is due, such as what follows
 * the end of an animation. On the gui thread, outside a refresh.
 *
 * @param fn   The function, called with @p user.
 * @param user For @p fn.
 * @retval 0  Done.
 * @retval -1 @p fn is NULL, gui_init() was not called, or out of memory.
 */
int gui_after_frame(void (*fn)(void *user), void *user);

/**
 * @brief Whether /sys, the system files' partition, is mounted.
 *
 * Looks it up in Zephyr's table of mounted file systems: it opens no file and does not read the
 * flash. Why /sys is not mounted is only in Zephyr's own log. From any thread.
 *
 * @retval true  /sys is mounted: drive S: reads it.
 * @retval false It is not.
 */
bool gui_sys_mounted(void);

/**
 * @brief GUI font statistics excluding allocator overhead.
 *
 * A face is one TinyTTF instance for one file, resource revision and pixel size, shared by
 * every page. A view is the font a label uses: an ordered list of faces. An unused face stays
 * idle up to CONFIG_JANUS_FONT_IDLE_FACES.
 */
struct gui_font_stats {
	/** Open font backings, their cursors, cached 2 KiB file pages and page hits and misses. */
	unsigned int files, readers, pages, hits, misses;
	/** Faces some view or page uses, and unused faces kept for reuse. */
	unsigned int faces_live, faces_idle;
	/** Live views. */
	unsigned int views;
	/** Faces created and destroyed, and the destroyed ones evicted by the idle limit. */
	uint32_t created, destroyed, evicted;
	/** Lookups of a code point no face of a view has; see gui_font_stats(). */
	uint32_t missing;
	/**
	 * Lookups of an emoji's private code point no face has, drawn as the view's U+25A1;
	 * counted as missing is, and never as missing unless no face has U+25A1 either.
	 */
	uint32_t placeholders;
};
/**
 * @brief Take a font statistics snapshot on the GUI thread.
 *
 * A view logs and counts each of its first eight missing code points once. After that each
 * lookup of another missing code point counts again, so the count is exact while it is small.
 *
 * @param out Receives live counts and cumulative totals.
 */
void gui_font_stats(struct gui_font_stats *out);

/**
 * @brief The file a font looks a character up in first, for tests and diagnosis.
 *
 * For a font of a page the first of its list, which the language in use as the page was built
 * put there.
 *
 * @param font A font.
 * @return Its S: path, valid while the font is; NULL for a font built in.
 */
const char *gui_font_file(const lv_font_t *font);

/** Why the recovery screen shows: only the line it prints differs. */
enum gui_recovery_why {
	/** /sys is not mounted. */
	GUI_RECOVERY_NO_SYS,
	/** /sys is mounted, but the watch face's page does not load at boot. */
	GUI_RECOVERY_NO_FACE,
};

/**
 * @brief Show the recovery screen instead of anything else.
 *
 * Cleans the screen and builds, in C, an error icon, a title and a line asking to reflash the
 * watch, with the icon and font built into the firmware: it reads nothing from /sys. Prints a
 * line saying why. Nothing on it reacts to touch; the gui's main loop goes on, and nothing else
 * is to be shown after it. On the gui thread, after gui_init().
 *
 * @param why What went wrong.
 */
void gui_recovery_show(enum gui_recovery_why why);

/**
 * @brief Register a piece of the system's own screens, one of /sys/system/: a component to
 *        build again and again, as the window management's pages put it together.
 *
 * Its elements may be bound to the system's state topics, as an app's page is, but it has no
 * topics or events of its own. Kept for good, at most 12 of them; registering a name again does
 * nothing.
 * On the gui thread.
 *
 * @param name Its name, for gui_component_create(): "face_picker"; kept, not copied.
 * @param path Its XML file: "S:system/face_picker.xml".
 * @retval 0  Registered, now or before.
 * @retval -1 The file does not load.
 */
int gui_component_register(const char *name, const char *path);

/**
 * @brief Build a component gui_component_register() registered.
 *
 * Whole or not at all, as gui_page_create(), and with its bindings caught up before it returns.
 * It goes with its parent, or by lv_obj_delete(). On the gui thread.
 *
 * @param parent Where to build it.
 * @param name   Its name.
 * @return What it built; NULL if @p name is not registered or it does not build.
 */
lv_obj_t *gui_component_create(lv_obj_t *parent, const char *name);

/**
 * @brief Advance the latest speculative tree one unit on the GUI thread.
 * @param name Stable component identifier.
 * @param path Ready logical resource path.
 * @return Zero for another turn, 1 when ready or -1 on failure.
 */
int gui_component_prepare(const char *name, const char *path);
/**
 * @brief Adopt a prepared tree or build from the current staged revision.
 * @param parent Destination parent.
 * @param name Stable component identifier.
 * @param path Logical path for a ready request.
 * @return Completed tree or NULL on failure.
 */
lv_obj_t *gui_component_take(lv_obj_t *parent, const char *name, const char *path);
/**
 * @brief Tell what a Switch, a Slider or a Picker of a component shows.
 *
 * It is the number that the onChange of an app's page carries. A component has no events of its
 * own: who builds it hears of a change by LV_EVENT_VALUE_CHANGED of the control, and asks for it
 * then.
 *
 * @param control The control.
 * @param value Set to it. Untouched for any other object.
 * @return True for such a control.
 */
bool gui_component_value(lv_obj_t *control, int32_t *value);

/**
 * @brief Cancel preparation or release an unused component.
 * @param name Identifier of the component whose last view has been deleted.
 */
void gui_component_release(const char *name);

/**
 * @brief Get the gui's executor.
 *
 * Callbacks of subscriptions on it run on the gui thread, where LVGL may be called.
 *
 * @return The executor, or NULL before gui_init().
 */
dc_exec_t gui_dc_exec(void);

#ifdef __cplusplus
}
#endif

#endif /* GUI_GUI_H */
