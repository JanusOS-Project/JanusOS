/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief A program's version as its bytes carry it: "JanusOS 0.2", the name, a space and a
 * version that starts with a digit, up to its NUL, as main/ prints it and the web page reads it
 * (tools/webota/src/kind.js). Found as the program comes in, a piece at a time, for the boot
 * record (boot/record.h), so that JBM can say which JanusOS it starts.
 */
#ifndef BOOT_VERSION_H
#define BOOT_VERSION_H

#include "boot/record.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Bytes of a program's name at most: "Janus Boot Manager". */
#define BOOT_VERSION_NAME 18
/**
 * Bytes of a version at most, whatever the name: "10.10.10-1a2b3c4-dirty+trace"
 * (cmake/janus_version.cmake). With JBM's name before it that is what DEVICE_INFO has room for
 * (dfu/dfu.h). The record keeps less, 23 after "JanusOS ": there the end is cut off.
 */
#define BOOT_VERSION_LEN 28

/** The search, the caller's. */
struct boot_version_scan {
	const char *name;
	size_t name_len;
	/** Bytes of "name " matched, then of the version taken */
	size_t at, len;
	bool found;
	/** "name version", with its NUL, once found */
	char text[BOOT_VERSION_NAME + 1 + BOOT_VERSION_LEN + 1];
};

/**
 * @brief Start looking for name's version.
 *
 * @param s    The scan.
 * @param name The program's name, "JanusOS" or "Janus Boot Manager": BOOT_VERSION_NAME at most.
 */
void boot_version_start(struct boot_version_scan *s, const char *name);

/**
 * @brief The program's next len bytes.
 *
 * @param s   The scan.
 * @param buf The bytes.
 * @param len How many.
 */
void boot_version_feed(struct boot_version_scan *s, const void *buf, size_t len);

/**
 * @brief "name version", the first found, or NULL for none so far.
 *
 * @param s The scan.
 *
 * @return The text, the scan's.
 */
const char *boot_version(const struct boot_version_scan *s);

#ifdef __cplusplus
}
#endif

#endif /* BOOT_VERSION_H */
