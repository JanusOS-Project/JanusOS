/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The launcher, the menu of apps on a honeycomb grid, as the rest of the firmware sees it.
 *
 * Nobody opens it from here: it registers with navigation (nav_menu_register()), which routes the
 * crown presses to it. Here is what the window management asks of it, and what the diagnostics
 * and the tests read. All of it on the gui thread.
 */
#ifndef WM_LAUNCHER_H
#define WM_LAUNCHER_H

/** The cache of icons drawn ahead. It is empty while the menu is closed; opening starts it over. */
struct launcher_cache_stats {
	/** Bytes of the icons it holds now, and the most it has held since the menu opened. */
	unsigned used, peak;
	/** How many icons it holds now. */
	unsigned entries;
	/** Icons drawn since the menu opened: from the cache, and anew as it had none that fits. */
	unsigned hits, misses;
};

/**
 * @brief Read the counters of the icon cache.
 *
 * @return A copy of them, those of the last opening while the menu is closed.
 */
struct launcher_cache_stats launcher_cache_read(void);

/** The picture of the closed menu's grid, kept for the next opening to start with. */
struct launcher_standby_stats {
	/** Pictures made ahead since the boot, while the root was idle. */
	unsigned built;
	/** Pictures asked for since the boot: there and up to date, or not. */
	unsigned hits, missed;
	/** Bytes of the picture held now; 0 without one. */
	unsigned bytes;
};

/**
 * @brief Read the counters of the standby picture.
 *
 * @return A copy of them; built stays 0 without CONFIG_JANUS_LAUNCHER_STANDBY.
 */
struct launcher_standby_stats launcher_standby_read(void);

/**
 * @brief Register the menu with navigation, and have its standby picture made ahead; once.
 *
 * The picture is made in idle turns after the next frame, with the root on top.
 */
void launcher_prepare(void);

/** What the menu shows, or showed last while it is closed. */
struct launcher_view {
	/** Where the grid's middle is, in px from the screen's middle. */
	int x, y;
	/**
	 * Its zoom, #HONEY_OVERVIEW_ZOOM to #HONEY_MAX_ZOOM; 0 before the menu is first opened and
	 * after launcher_reclaim().
	 */
	int zoom;
	/**
	 * How far the crown has grown the preview of the middle icon's page, from 0, as
	 * honey_preview_progress() has it.
	 */
	int preview;
	/** Grid reveal progress while moving, 0 to #TR_ONE; negative when stationary. */
	int reveal;
};

/**
 * @brief Tell what the menu shows.
 *
 * @return Its view at this moment.
 */
struct launcher_view launcher_viewport(void);

/**
 * @brief Tell whether the menu is on its way somewhere: opening, closing, or launching.
 *
 * Dragging the grid or turning the crown is not.
 *
 * @return Non-zero while it is, a picture it still waits for included; 0 otherwise.
 */
int launcher_animating(void);

/**
 * @brief Bring the menu to rest at once, for what comes over it.
 *
 * What moves is where it was going: the menu is open or closed, an application is in front or its
 * icon in the grid, and the grid stands still. An application that was asked for and is not ready
 * yet is given up. An open menu that rests, and a closed one, stay as they are.
 */
void launcher_settle(void);

/**
 * @brief Give back what the closed menu keeps, for memory: its standby picture and its place.
 *
 * The next opening starts at the middle of the grid. An open menu stays as it is.
 */
void launcher_reclaim(void);

#endif
