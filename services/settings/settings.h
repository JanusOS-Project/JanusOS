/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The settings service, inside services/ only; it starts with settings_start() (core/svc.h).
 */
#ifndef SERVICES_SETTINGS_SETTINGS_H
#define SERVICES_SETTINGS_SETTINGS_H

/*
 * Load the settings from storage again, over the defaults, and publish them, as at boot but
 * without holding services_wait_ready(); for the tests, which start over on the same flash
 * this way. Returns at once, the settings come later from the storage thread: 0, or -1 if
 * storage would not load.
 */
int settings_reload(void);

#endif /* SERVICES_SETTINGS_SETTINGS_H */
