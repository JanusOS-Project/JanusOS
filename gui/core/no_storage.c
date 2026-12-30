// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A check that the gui cannot reach the storage subsystem: only the services and the watch face
 * engine keep values of their own, and only they link janus_storage (services/CMakeLists.txt).
 * Built with the include paths of every other gui source, this file fails the build the day
 * storage/storage.h is found from them, as when janus_gui links janus_storage.
 */
#if __has_include("storage/storage.h")
#error "the gui sees storage/storage.h: only gui/watchface may keep values in storage"
#endif
