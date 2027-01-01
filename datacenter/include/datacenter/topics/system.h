/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief System topics, owned by the system service; system/storage by the storage service.
 *
 * These are system state: applications have no call that reads them (runtime/abi.h).
 */
#ifndef DATACENTER_TOPICS_SYSTEM_H
#define DATACENTER_TOPICS_SYSTEM_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Screen states. */
enum dc_screen_state {
	DC_SCREEN_OFF, /**< Dark. */
	DC_SCREEN_ON, /**< On; the GUI runs. */
};

/** Screen. */
struct dc_system_screen {
	/** An enum dc_screen_state. */
	uint8_t state;
};

/** State "system/screen". */
extern const struct dc_topic dc_system_screen;

/** Arguments of "system/reboot". */
struct dc_system_reboot {
	/** 1: into JBM's recovery menu (boot/state.h); 0: into JanusOS again. */
	uint8_t recovery;
};

/**
 * Command "system/reboot": reset the board. Arguments: struct dc_system_reboot; no result.
 * Answered only when the board does not reset, with DC_ENOENT: a board without the boot state
 * cannot ask JBM for its menu. For the settings' "reboot to recovery".
 */
extern const struct dc_topic dc_system_reboot;

/**
 * A string of system/device that cannot be obtained: U+2014, the em dash, in UTF-8. It needs no
 * translation and fits every script.
 */
#define DC_SYSTEM_UNKNOWN "\xe2\x80\x94"

/** What the device is: fixed while the system runs. */
struct dc_system_device {
	/** JanusOS's whole version, JANUS_VERSION_FULL (cmake/janus_version.cmake), cut short. */
	char version[32];
	/** The board's model, the devicetree root's model property, cut short. */
	char model[32];
	/** The device ID (Zephyr's hwinfo), its first 10 bytes at most, in upper-case hex. */
	char serial[24];
};

/**
 * State "system/device": published once by the system service before the GUI starts, never
 * changed while the system runs. A value that cannot be obtained is #DC_SYSTEM_UNKNOWN, as the
 * serial number of a board without a device ID.
 */
extern const struct dc_topic dc_system_device;

/** The JBM beside this JanusOS in the flash, the one the watch starts first (boot/jbm.h). */
struct dc_system_boot_manager {
	/** Its version alone, "0.0.2" or "0.0.1-1a2b3c4+debug"; "" where it is not known. */
	char version[32];
};

/**
 * State "system/boot_manager": published once by the confirmation of a start
 * (services/confirm.h), after the UI's first frame, as the version is read from the flash; never
 * changed while the system runs, as only JBM changes JBM, and restarts then. Without a value: not
 * read yet.
 */
extern const struct dc_topic dc_system_boot_manager;

/** What system/storage holds. */
enum dc_storage_state {
	DC_STORAGE_UNKNOWN, /**< Not measured yet. */
	DC_STORAGE_MEASURED, /**< The sizes are those of the volume mounted at /user. */
	/** /user is not attached or not mounted, or could not be measured: the sizes are 0. */
	DC_STORAGE_UNAVAILABLE,
};

/** The volume at /user: its size and what is in use, in KiB, rounded down. */
struct dc_system_storage {
	/** An enum dc_storage_state. */
	uint8_t state;
	/** Its size. */
	uint32_t total_kib;
	/** In use, total_kib - free_kib. */
	uint32_t used_kib;
	/** Free. */
	uint32_t free_kib;
};

/**
 * State "system/storage", published by the storage service on its own thread: unknown from the
 * start, then measured once /user is mounted or formatted, and on system/storage_refresh.
 */
extern const struct dc_topic dc_system_storage;

/**
 * Command "system/storage_refresh": measure /user again, then publish system/storage before the
 * reply. No arguments, no result; the reply is #DC_OK. Within 5 s of the last measurement it
 * replies at once without measuring, so a page may ask each time it appears.
 */
extern const struct dc_topic dc_system_storage_refresh;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_SYSTEM_H */
