/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A watch test of a development image, from RAM but for the two of speeds
 * (JANUS_TEST_STEPS_INSTALLED), as a table of steps, for the HK10 Pro Max+ only
 * (watch_steps.c). Each step sends one event through the watch's own input devices, as the
 * hardware sends it, or does what the table's action does, and opens a window, which closes once
 * what the event set off has settled; the step says what the window must show then. The runner
 * notes each event WM gives a layer and each call into the haptics backend through link wrappers,
 * judges each window on the gui thread as it closes, logs a line for it and ends with one pass or
 * FAIL line. All of it on the gui thread but the wrappers.
 *
 * A table is one file, steps/<name>.c, which defines ws_table; -DJANUS_TEST_RAM_STEPS=<name>
 * links it and the runner into the image (main/CMakeLists.txt, watch_steps.cmake), and main.c
 * calls watch_steps_poll(). A new table changes neither.
 *
 * The page shown is the page on top of the page manager's stack; with none, the page of the
 * root's middle cell with the root on top, or the home page of the destination in front with the
 * launched or the visited layer on top; none with another layer on top. While a layer has a screen
 * of its own loaded in the place of the pages' (layer_screen()), as the control center has, it is
 * the page of that screen which is not hidden, whatever is under it.
 *
 * On a board whose display does not start the runner tells the performance monitor
 * (CONFIG_JANUS_GUI_PROFILE) of a frame as shown once it is drawn, as nothing else does there: its
 * times then have neither the transfer to a panel nor the wait for its scan in them, and a scan is
 * the refresh period.
 */
#ifndef JANUS_TESTS_WATCH_STEPS_H
#define JANUS_TESTS_WATCH_STEPS_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

/** What a step does as its window opens. */
enum ws_event {
	/** Nothing: the window reads what the one before left. */
	WS_NOTHING,
	/** A turn of the crown of ws_step::contacts, all at once, through the crown device. */
	WS_TURN,
	/** A press of the crown, held 65 ms, through the port's buttons. */
	WS_PRESS,
	/**
	 * A press of the side key, held 100 ms as a finger holds it, through the port's buttons.
	 * The port tells WM that the key is down, too, on which what the press opens is made ready
	 * (docs/architecture/control-center.md); the press reaches WM as the key comes up.
	 */
	WS_SIDE_PRESS,
	/**
	 * A tap, held 60 ms, through the touch panel, at the center of the object of the page
	 * shown whose XML id is ws_step::id, or else at the point ws_step::at gives. An object
	 * that is not there or not on the screen, or no point on the screen, stops the run.
	 */
	WS_TAP,
	/** A drag through the touch panel from right to left across the middle of the screen. */
	WS_SWIPE,
	/**
	 * A drag through the touch panel from left to right across the middle of the screen that
	 * starts within CONFIG_JANUS_GESTURE_EDGE_PX of the left edge: the edge swipe, WS_SWIPE's
	 * drag mirrored.
	 */
	WS_EDGE_SWIPE,
	/**
	 * A slow drag through the touch panel, 200 px up or down the middle column at 5 px every
	 * 16 ms, held still before the finger lifts, so that what follows the finger stops with it.
	 */
	WS_DRAG_UP,
	WS_DRAG_DOWN,
	/**
	 * No input: ws_step::action, on the gui thread, as the window opens and at each turn of the
	 * gui thread after it until it is done.
	 */
	WS_ACTION,
};

/** The contacts of so many detents of the crown, for ws_step::contacts. A Scroll moves by its step
 * for each. */
#define WS_DETENTS(n) (4 * (n))

/**
 * The contacts that take a Picker so many options on, as many as they are when it is turned slowly:
 * more than a detent each. A single detent from rest brings one option, too
 * (docs/architecture/input.md, "Wheels").
 */
#define WS_OPTIONS(n) (CONFIG_JANUS_GUI_WHEEL_PHASES * (n))

/** What the panel must be as a window closes. */
enum ws_panel {
	/** Lit, DC_SCREEN_ON: what every step that says nothing else expects. */
	WS_LIT,
	/**
	 * Off, DC_SCREEN_OFF, as the port turns it off by itself once the screen timeout has passed
	 * without input. The window settles only once the panel is off: give it the time
	 * (ws_step::settle_ms).
	 */
	WS_DARK,
	/**
	 * Lit again by the window's event, a WS_PRESS sent with the panel off, as a window that
	 * expects WS_DARK leaves it; another event, or a panel that is not off as the window opens,
	 * fails the window. The port consumes a press that wakes the panel (ports/port_default.c):
	 * it reaches WM not at all, whatever ws_step::taker says. The window settles only once the
	 * panel is lit.
	 */
	WS_LIT_AGAIN,
};

/** ws_step::target for the root of the page shown, which has no XML id of its own. */
extern const char ws_page_root[];

/** ws_step::front for no destination in front. */
extern const char ws_none[];

/** Settings' name in the catalog, for ws_launcher_icon(); the watch face's is NULL. */
#define WS_SETTINGS "preferences"

/**
 * @brief Tell where the launcher draws a destination's icon at its viewport as it is, for
 *        ws_step::at and the checks.
 *
 * On a grid of the runner's own, filled from the catalog as the launcher's (wm/launcher/model.h):
 * wherever the image's destinations put it.
 *
 * @param name Its name in the catalog, NULL for the watch face.
 * @param x    Set to the middle of the icon, across.
 * @param y    The same, down.
 * @return False for one that is not drawn, or that the catalog has not.
 */
bool ws_launcher_icon(const char *name, int *x, int *y);

/**
 * @brief Tell whether the launcher is at rest with a destination's icon in the middle of the
 *        screen: the one it was left for last, or the watch face's as it opens from that.
 *
 * @param name Its name in the catalog, NULL for the watch face.
 * @param note Where to write what was seen, as a ws_step::check does.
 * @param size The size of @p note, in bytes.
 * @return True if it is.
 */
bool ws_launcher_rests(const char *name, char *note, size_t size);

/**
 * @brief Report a finger at a point of the touch panel, or its lift there.
 *
 * For a step's action whose touches no event has: it reports the contacts and the lift itself.
 *
 * @param x,y  The point.
 * @param down Whether the finger is on the panel.
 * @return 0, or what the input subsystem returned.
 */
int ws_touch(int x, int y, bool down);

/**
 * @brief Report contacts of the crown as its encoder does, for the action of a ws_step::scripted
 *        step.
 *
 * @param phases  Quarters of a detent, signed.
 * @param detents The detents passed with them.
 * @return 0, or what the input subsystem returned.
 */
int ws_crown(int phases, int detents);

/** @brief Report the crown's key, down or up, as ws_crown() reports contacts. */
int ws_crown_key(bool down);

/** @brief The same for the side key. */
int ws_side_key(bool down);

/**
 * @brief Set the system's language as Settings does, with settings/locale_set, for a
 *        ws_step::action.
 *
 * The first call asks; the ones after it wait for the reply, at most 2 s.
 *
 * @param language The language's code, the same at each call until the reply has come.
 * @return As ws_step::action: 0 once the settings service has set it, more than 0 until then,
 *         less than 0 if it refused, gave no reply in time or could not be asked.
 */
int ws_set_language(const char *language);

/** The labels on the screen, with their text. */
struct ws_labels {
	/** How many there are. */
	unsigned all;
	/** How many of them have a Chinese character in their text. */
	unsigned han;
};

/** @brief Count the labels on the screen, for ws_step::until and ws_step::check. */
struct ws_labels ws_labels(void);

/** @brief How many code points no font had, gui_font_stats(), since the first window opened. */
unsigned ws_missing(void);

/** The windows, counted from 1, whose launcher viewport a later one can be compared with. */
#define WS_VIEWS 32

/** Any number of a rhythm's pulses, for ws_step::score, none among them. */
#define WS_ANY UINT_MAX

/** A step: its event, and what its window must show once it has settled. */
struct ws_step {
	/** For the log: the row of the test's design and what it does. */
	const char *what;
	/** The event. */
	enum ws_event event;
	/**
	 * For WS_TURN: the contacts of the crown, a quarter of a detent each, signed, positive
	 * toward the end of the content: WS_DETENTS() or WS_OPTIONS().
	 */
	int contacts;
	/** For WS_TAP: the XML id of the object tapped. */
	const char *id;
	/**
	 * For WS_TURN, WS_PRESS and WS_SIDE_PRESS: the layer on top as the event reaches WM, which
	 * takes it; NULL when the layer on top leaves it, as it does a side press that opens the
	 * control center. Every other event, and a press that wakes the panel (WS_LIT_AGAIN),
	 * reaches WM not at all.
	 */
	const char *taker;
	/** The layer on top. */
	const char *layer;
	/** The app in the middle of the root, root_current(); NULL for a system page. */
	const char *app;
	/** The pages open over the app's own, pm_depth(). */
	unsigned depth;
	/**
	 * The active crown target of the page shown, gui_crown_active(): its XML id, ws_page_root,
	 * or NULL for none, which is also what a layer that shows no page shows. It alone of what
	 * is not hidden has LV_STATE_FOCUSED in the page.
	 */
	const char *target;
	/** The target's value at rest: a Scroll's scroll position in px, or a Picker's or a
	 * Slider's value. */
	int value;
	/** value counts from the Scroll's last scroll position, read as the window closes. */
	bool from_end;
	/** value is not judged, as one known only once the test runs: ws_step::check judges it. */
	bool any_value;
	/**
	 * The pulse that starts in the window, "detent", "edge" or "alert", or NULL for none. It is
	 * the only one, unless ws_step::several.
	 */
	const char *pulse;
	/**
	 * At least one pulse starts, the last of them ws_step::pulse, and any before it a detent. A
	 * long turn is felt as what it moves passes its marks, as often as a motor can tell apart,
	 * which is no fixed number.
	 */
	bool several;
	/**
	 * How many pulses of a rhythm start in the window, those of the haptics service's scores
	 * (haptics/score), which it plays by itself as time goes on: beside ws_step::pulse, or
	 * WS_ANY for a window of which it is not known how much of the rhythm falls into it. 0 for
	 * none.
	 */
	unsigned score;
	/** How long each of them is, in ms. */
	unsigned score_ms;
	/**
	 * For WS_TAP without an id: where to tap, worked out on the gui thread as the window
	 * opens, for what is drawn without XML ids, such as a launcher cell. Returns false for
	 * nowhere.
	 */
	bool (*at)(int *x, int *y);
	/** The destination in front, am_foreground()'s name, or ws_none; NULL checks nothing. */
	const char *front;
	/**
	 * The XML id of a label of the page shown that must be on the screen and show
	 * ws_step::text; NULL checks nothing.
	 */
	const char *label;
	/** The text that label must show. */
	const char *text;
	/**
	 * An earlier window, counted from 1 as the lines count them and at most WS_VIEWS, whose
	 * launcher viewport, launcher_viewport() as each window closes, this window's must equal;
	 * 0 checks nothing. A test that has one logs each window's viewport.
	 */
	unsigned view;
	/**
	 * What else the window must show, judged by the table on the gui thread as the window
	 * closes, once settled: returns whether it does, and may write what it saw into note,
	 * size bytes, for the line; NULL checks nothing.
	 */
	bool (*check)(char *note, size_t size);
	/**
	 * For WS_ACTION: what the step does instead of an event, on the gui thread. Called as the
	 * window opens and at each turn of the gui thread after it until it returns 0, done; more
	 * than 0 to be called again at the next turn; less than 0 for refused, which fails the
	 * window as a refused report does and ends the run after it.
	 */
	int (*action)(void);
	/**
	 * For WS_ACTION: the action turns or presses the crown or presses the side key itself, as
	 * often as it likes. What reaches WM and the pulses of the window are then not noted, and
	 * only the rest is judged.
	 */
	bool scripted;
	/**
	 * What else the window waits for before it settles, judged on the gui thread at each turn
	 * once the rest has settled: returns whether it has come; NULL waits for nothing more.
	 */
	bool (*until)(void);
	/**
	 * What the panel must be as the window closes; WS_LIT unless set. A step that sets another
	 * logs the panel's state, DC_SCREEN_*, in its line.
	 */
	enum ws_panel panel;
	/**
	 * The longest the window may take to settle, in ms from its opening, for what takes longer
	 * than the default, such as a timeout of the system's; 0 for the default, 3 s.
	 */
	unsigned settle_ms;
	/**
	 * The longest the first motion the window's event asks for may take to show, in ms from the
	 * finger's lift or the button's press (docs/architecture/performance.md). A window without
	 * such a motion fails. 0 checks nothing.
	 */
	unsigned respond_ms;
	/**
	 * An earlier window, counted from 1 as the lines count them and at most WS_VIEWS, that
	 * this one's motions must keep up with: the share of the panel's scans that got a new
	 * frame while they went on is at most 5 percent below that window's. Pauses of over
	 * 100 ms are not counted. 0 checks nothing.
	 *
	 * Both are judged in an image with CONFIG_JANUS_GUI_PROFILE only, whose lines show both for
	 * every window.
	 */
	unsigned pace_as;
};

/**
 * The two steps from Settings' root, as it opens, to its page General: the list turned past its
 * end, felt last, where the page's row is, and a tap on that.
 *
 * @param settings_ The root's title, in the language of the watch.
 * @param general_  The page's.
 */
#define WS_TO_GENERAL(settings_, general_)                                               \
	{ .what = "settings turn +40",                                                   \
	  .event = WS_TURN,                                                              \
	  .contacts = WS_DETENTS(40),                                                    \
	  .taker = "launched",                                                           \
	  .layer = "launched",                                                           \
	  .front = WS_SETTINGS,                                                          \
	  .target = "list",                                                              \
	  .from_end = true,                                                              \
	  .label = "title",                                                              \
	  .text = (settings_),                                                           \
	  .pulse = "edge",                                                               \
	  .several = true },                                                             \
	{                                                                                \
		.what = "tap general", .event = WS_TAP, .id = "general", .layer = "app", \
		.front = WS_SETTINGS, .depth = 1, .target = "list", .label = "title",    \
		.text = (general_)                                                       \
	}

/** A test. */
struct ws_test {
	/** What its log lines start with, e.g. "crown pages test". */
	const char *name;
	/** Its steps, in order. */
	const struct ws_step *steps;
	/** How many. */
	size_t nsteps;
	/**
	 * What the test puts back as its run ends, such as a clock it has set; NULL for nothing.
	 * Called on the gui thread however the run ends: after the last window, after one that
	 * ends the run early, when the run overruns its time and when the watch never gets ready
	 * for it, and so also before the test has changed anything. Called at each turn of the
	 * gui thread until it returns 0, done, or less than 0, which the run counts as a
	 * failure, as it does an end that takes longer than 20 s. The run's result comes after it.
	 */
	int (*finish)(void);
	/** The longest the whole run may take, in ms from the runner's first call; 0 for the
	 * default, 2 min. */
	unsigned total_ms;
};

/** The image's test: what its table file, steps/<name>.c, defines, and the runner runs. */
extern const struct ws_test ws_table;

/**
 * @brief Run ws_table, a step at a time; main.c calls it at every turn of the gui thread once
 *        the root is up.
 *
 * The first call starts the run's clock. 5 s later the watch must be lit, on a normal or low
 * battery reading, with nothing held and the root on top. With JANUS_TEST_STEPS_LANGUAGE the
 * runner then sets that language and waits another 5 s, for what is read ahead of the pages to
 * come, and puts the language back as the run ends. The first step follows at once, and
 * each one after as soon as the window before has settled. The run ends after the last window,
 * or after a window that missed its settle, could not send its event or found the panel other
 * than its step expects; it calls ws_test::finish until that is done and logs its result. A wake
 * every 200 ms keeps the gui thread turning while the run goes on, lit or dark, so its deadlines
 * hold behind a dark panel too. Later calls do nothing.
 */
void watch_steps_poll(void);

#endif /* JANUS_TESTS_WATCH_STEPS_H */
