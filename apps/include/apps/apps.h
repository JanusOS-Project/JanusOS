/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The apps built into the firmware, as the kernel sees them.
 *
 * Each app is two parts. Its description and its topics, here, are the kernel's: the topics
 * hold the datacenter's state of them, which the app may not touch. Its code, in
 * apps/<app>/app/, runs in user mode, in the app's own domain, and sees only the sdk.
 *
 * The catalog of launcher destinations takes the same descriptors for the system surfaces,
 * which window management defines next to their controllers; nothing here refers to them.
 */
#ifndef APPS_APPS_H
#define APPS_APPS_H

#include "datacenter/datacenter.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A page of an app. */
struct apps_page {
	/** Its name, unique in the app, which a page opening it gives: "main", "second". */
	const char *name;
	/** Its XML file on drive S:, e.g. "S:apps/counter/second.xml". */
	const char *path;
};

/**
 * The controller of a system surface, called on the GUI thread
 * (docs/architecture/system-surfaces.md).
 */
struct apps_system {
	/**
	 * A launch is about to build the surface's page, and shows it from then on, before enter:
	 * whatever the page binds is to be up to date when this returns. It publishes that and
	 * nothing else. It subscribes to nothing and starts nothing, as the launch may be given up,
	 * without a call of leave, and it may come again. NULL if what the page shows first is
	 * right without it.
	 */
	void (*prepare)(void);
	/** The surface becomes the foreground. Returns 0, or -1 to refuse. */
	int (*enter)(void);
	/** The surface stops being the foreground; pending edits are dropped. */
	void (*leave)(void);
	/**
	 * A page of the surface opened over another has closed, whatever closed it, or its
	 * opening was given up; page is its name in the descriptor. Called once for each, with
	 * the page gone: never for the page a launch shows, and after leave for the pages still
	 * open then, the top one first. It opens and closes no page itself. NULL if the surface
	 * needs no such call.
	 */
	void (*page_closed)(const char *page);
};

/**
 * A launcher destination: an application, whose code runs in user mode, or a system surface,
 * whose logic is a window-management controller on the GUI thread. Exactly one of entry and
 * system is set.
 */
struct apps_desc {
	/** Its name, which its topics' names start with. */
	const char *name;
	/**
	 * Its pages, npages of them, at least one; the first is the default entry. An
	 * application's are under S:apps/, a system surface's under S:system/<name>/.
	 */
	const struct apps_page *pages;
	size_t npages;
	/** Where its code starts, in user mode; NULL for a system surface. */
	void (*entry)(void *arg);
	/** Its state topics, ntopics of them. */
	const struct dc_topic *const *topics;
	size_t ntopics;
	/** Its event topic. */
	const struct dc_topic *events;
	/* Legacy manifests use the first page for both entries. */
	const char *home;
	const char *root_page;
	/* A launcher symbol (wm/launcher/icons.c). */
	const char *icon;
	/* Defaults to the stable name; "@key" is the entry key of the language in use. */
	const char *title;
	unsigned int flags;
	/** Set for a system surface, whose entry is NULL. */
	const struct apps_system *system;
	/**
	 * A feature of the connected phone that it makes no sense without: a #DC_U8 field of
	 * "phone/features" (datacenter/topics/phone.h). Until the phone has it none of its code
	 * runs, and its box has a line of the system's that tells the user why
	 * (docs/architecture/phone-features.md). Only with #APP_NO_ROOT. NULL if it needs none.
	 */
	const char *needs;
	/**
	 * A state that has a value only on a watch that has what the destination is about, a sensor
	 * for one. Without a value the destination is not there: no icon stands for it, and no name
	 * opens it. Whoever owns the state publishes it before the first page is built, or never
	 * (docs/architecture/system-surfaces.md#only-on-some-watches). Only with #APP_NO_ROOT, as
	 * the strip is made before there is any state. NULL if every watch has the destination.
	 */
	const struct dc_topic *only_with;
};

/** A flag of struct apps_desc: it has no page in the root's strip, only in the launcher. */
#define APP_NO_ROOT 1U
/** A flag: the launcher does not show it. Its name still opens it. */
#define APP_HIDDEN 2U
/**
 * A flag: it may be ended while suspended, when memory is short, and started again later, also
 * after it ended by itself. Re-entry owns resetting or restoring static state. No pointers to old
 * runtime handles or threads may survive a restart.
 */
#define APP_RESTARTABLE 4U
/** A flag: nothing opens it. The launcher shows its icon on a dim tile, which does nothing. */
#define APP_UNAVAILABLE 8U
/**
 * A flag: it goes on running behind the foreground instead of being suspended, as long as it is
 * among the last CONFIG_JANUS_BACKGROUND_APPS of them in use.
 */
#define APP_BACKGROUND 16U

/** Boot-time, borrowed immutable descriptors. Enumeration never creates a runtime. */
struct apps_catalog {
	const struct apps_desc *const *items;
	size_t count;
};

/**
 * @brief Check a catalog: names, topics, page paths, what is needed of a phone and of the watch,
 * and exactly one of entry and system in each destination. One without any is valid. Supply a
 * resource probe for package audits. Normal startup does no file I/O.
 *
 * @param catalog The destinations to check.
 * @param exists  NULL, or a probe that each page path must satisfy.
 * @return true if every destination is valid, false otherwise.
 */
bool apps_validate(const struct apps_catalog *catalog, bool (*exists)(const char *path));
/**
 * @brief The registered catalog, in launcher order, with the destinations that this watch does not
 * have: apps_present() tells them.
 *
 * @return The catalog apps_register() bound, or apps_builtin before it.
 */
const struct apps_catalog *apps_catalog(void);

/**
 * @brief Tell whether this watch has a destination (only_with).
 *
 * @param app The destination.
 * @return false if the watch does not have what @p app is about, or @p app is NULL.
 */
bool apps_present(const struct apps_desc *app);

/**
 * @brief Find a destination in a catalog by its name.
 *
 * @param catalog The catalog.
 * @param name    The name.
 * @return Its descriptor, or NULL if there is none that is apps_present(), or @p catalog or @p name
 *         is NULL.
 */
const struct apps_desc *apps_find(const struct apps_catalog *catalog, const char *name);

/**
 * @brief Find a page of a destination by its name.
 *
 * @param app  The destination, #APP_UNAVAILABLE or not.
 * @param name The page's name.
 * @return The page, or NULL if there is none, or @p app or @p name is NULL.
 */
const struct apps_page *apps_page_find(const struct apps_desc *app, const char *name);

/**
 * @brief Bind the firmware's catalog, in place of apps_builtin.
 *
 * Bind once during startup, before other threads read it. Rebinding the identical table is a no-op.
 *
 * @param items The destinations, @p count of them, in launcher order. The table and descriptors
 *              must outlive the system.
 * @param count How many.
 * @retval 0  It is the catalog, now or already.
 * @retval -1 Another one is bound already, or apps_validate() refuses this one: nothing changes.
 */
int apps_register(const struct apps_desc *const *items, size_t count);

/**
 * @brief Find a destination of apps_catalog() by its name.
 *
 * @param name The name.
 * @return As apps_find().
 */
const struct apps_desc *apps_lookup(const char *name);

/**
 * @brief Tell which page a destination is entered at.
 *
 * @param app  The destination.
 * @param root 0 for the page a launch shows, home; else the one in the root's strip, root_page.
 *             Without root_page that is home too, and without home its first page.
 * @return The page, or NULL if @p app is NULL or #APP_UNAVAILABLE, has no such page, or is asked
 *         for its root page and is #APP_NO_ROOT.
 */
const struct apps_page *apps_resolve(const struct apps_desc *app, int root);

/**
 * The built-in apps, if there are any (apps/builtin.c); the watch face is none. main/ appends
 * window management's system surfaces to them for the firmware's catalog (apps_register()).
 */
extern const struct apps_desc *const apps_builtin[];
/** How many there are. */
extern const size_t apps_builtin_count;

/**
 * @brief The table of topics for dc_init(): the system's (datacenter/topics/topics.h), then each
 * app's state topics and its event topic, in the apps' order.
 *
 * @param count Set to how many.
 * @return The table, allocated once and kept for good, or NULL out of memory.
 */
const struct dc_topic **apps_topic_table(size_t *count);

#ifdef __cplusplus
}
#endif

#endif /* APPS_APPS_H */
