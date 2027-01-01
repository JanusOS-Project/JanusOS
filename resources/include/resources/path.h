/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Which paths of S: name a resource, for its readers and writers alike, and the revision of
 *        what they name.
 *
 * S: shows the resources of the firmware, each replaced by the user's file of the same path, if
 * there is one and the build looks for them, resource_overrides() (docs/architecture/resources.md).
 * Paths here are relative to it, without the "S:".
 */
#ifndef JANUS_RESOURCES_PATH_H
#define JANUS_RESOURCES_PATH_H

#include <stdbool.h>
#include <string.h>

/**
 * @brief Tell whether a path is under one of the directories that hold resources.
 *
 * Private settings and staging files are outside of them, so whoever serves or replaces a file
 * checks this and resource_path().
 *
 * @param path The path, or a directory's name alone; not NULL.
 * @return True if its first part is one of those directories.
 */
static inline bool resource_root(const char *path)
{
	static const char *const roots[] = {
		"apps", "faces", "fonts", "images", "lang", "system", "themes", NULL,
	};
	size_t n = strcspn(path, "/");

	for (size_t i = 0; roots[i]; ++i)
		if (strlen(roots[i]) == n && !strncmp(path, roots[i], n))
			return true;
	return false;
}

/**
 * @brief Tell whether this build reads the user's resources at all.
 *
 * Every reader asks this before it looks for one on /user. Without it, as in a release, what /user
 * has under the resources' directories is as if it was absent, and stays as it is.
 *
 * @return True with CONFIG_JANUS_RESOURCE_OVERRIDES.
 */
static inline bool resource_overrides(void)
{
#ifdef CONFIG_JANUS_RESOURCE_OVERRIDES
	return true;
#else
	return false;
#endif
}

/**
 * @brief Tell whether a path is well formed, and cannot lead out of where it starts.
 *
 * @param path The path; not NULL.
 * @return True if none of its parts is empty or starts with a dot, and it has no backslash, colon
 *         or control character. An empty path is not, nor one that starts or ends with a slash.
 */
static inline bool resource_path(const char *path)
{
	bool first = true;

	for (; *path; ++path) {
		if ((first && (*path == '.' || *path == '/')) || *path == '\\' || *path == ':' ||
		    (unsigned char)*path < 32 || *path == 127)
			return false;
		first = *path == '/';
	}
	return !first;
}

/**
 * @brief Tell the revision of the resources, to know whether a file read earlier may have changed.
 *
 * Whoever keeps something made from a resource keeps the revision it had then with it. From any
 * thread.
 *
 * @return The revision: any other number than before means that some resource has changed.
 */
unsigned int resource_revision(void);

/**
 * @brief Count a new revision. From any thread, once the new file is in place, or the old one gone.
 *
 * Only for a file that this build reads (resource_overrides()): whatever is loaded from then on is
 * loaded beside what the open pages have.
 */
void resource_changed(void);

#endif
