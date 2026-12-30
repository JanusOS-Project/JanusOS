/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The resource editor of a development build: the user's resources, listed, read and
 *        replaced over the link.
 *
 * The user's resources are the files of /user that S: shows in place of the firmware's own
 * (docs/architecture/resources.md); the firmware's are not reached from here. Only with
 * CONFIG_JANUS_RESOURCE_EDITOR, and a build without it does not show them. A request is, in order:
 *
 *  - one byte, the operation;
 *  - 4 bytes, little endian, an offset;
 *  - one byte, the length of the path, at most 192;
 *  - the path, relative to /user, without a NUL;
 *  - the operation's data.
 *
 * The operations:
 *
 *  - 1, list: the entry numbered by the offset, of a directory, or for an empty path of the
 *    directories that hold resources. The answer is a byte, 1 for a directory or else 0, the size
 *    in 4 bytes, little endian, and the name; empty past the last entry.
 *  - 2, read: the file from the offset on, as much as fits.
 *  - 3, put: a piece of a new version of the file, at most 8 MiB, from the offset on. The first is
 *    at 0, and each goes on where the one before ended. The file itself does not change yet.
 *  - 4, commit: replace the file by what was put. The offset is its size and the data its CRC-32
 *    (IEEE), in 4 bytes, little endian. The change is atomic and counts a revision.
 *  - 5, remove: delete the file, so that S: shows the firmware's again, if there is one.
 */
#ifndef JANUS_SERVICES_RESOURCES_H
#define JANUS_SERVICES_RESOURCES_H

#include <stddef.h>
#include <stdint.h>

/**
 * @brief Answer a request.
 *
 * It reads and writes the flash. One client at a time, from the link's thread: a put goes on from
 * the one before.
 *
 * @param request The request.
 * @param len     Its length.
 * @param out     Set to the answer.
 * @param cap     How much of it fits.
 * @return The answer's length, 0 for an empty one; or a negative errno: -EINVAL for a request that
 *         is not as above, for a path that is not under a resource directory, and for a put or a
 *         commit that does not go on from the one before; -EISDIR to remove a directory; -ENOBUFS
 *         for a name that does not fit; or the file system's.
 */
int resource_request(const uint8_t *request, size_t len, uint8_t *out, size_t cap);

#endif
