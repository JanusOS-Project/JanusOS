/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Window management started in one go: the app manager with the registered catalog
 * (apps_catalog()), the page manager, the layers, the watch face and the root. On the gui thread,
 * once the gui is up and /sys is mounted. And the system surfaces window management defines, for
 * the catalog.
 */
#ifndef WM_WM_H
#define WM_WM_H

#include "apps/apps.h"
#include "wm/root.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** wm_start()'s results. */
enum wm_start_rc {
	/** Waiting for staged resources. Poll again on a later GUI turn. */
	WM_STARTING = 1,
	/** Started, the root shown. */
	WM_STARTED = 0,
	/** A part before the root did not start, said in the log: nothing can be shown. */
	WM_START_FAILED = -1,
	/** All but the root started; nav_start() has said what failed. */
	WM_ROOT_FAILED = -2,
};

/**
 * @brief Start window management, its root's strip given, the watch face in the middle first.
 *
 * @param strip The root's places, n of them, kept by the caller for good (nav_start()).
 * @param n     How many.
 * @return An enum wm_start_rc.
 */
int wm_start(const struct root_entry *strip, size_t n);

/** @brief Poll visible layers and resume pending navigation on the GUI thread. */
void wm_poll(void);

/**
 * @brief The system surfaces, in launcher order: the destinations whose logic is a controller
 * of window management's on the GUI thread (docs/architecture/system-surfaces.md). main/ puts
 * them after apps_builtin in the firmware's catalog, before the data center's topic table is
 * built from it.
 *
 * @param count Set to how many.
 * @return Their descriptors, static and immutable.
 */
const struct apps_desc *const *wm_system_surfaces(size_t *count);

#ifdef __cplusplus
}
#endif

#endif /* WM_WM_H */
