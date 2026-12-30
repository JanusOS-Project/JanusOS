/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Settings, the first system surface (docs/architecture/system-surfaces.md): its descriptor, for
 * wm_system_surfaces().
 */

#ifndef JANUS_WM_SETTINGS_H
#define JANUS_WM_SETTINGS_H

#include "apps/apps.h"

/* Destination "preferences": the settings service owns the settings/ topics already */
extern const struct apps_desc settings_desc;

#endif /* JANUS_WM_SETTINGS_H */
