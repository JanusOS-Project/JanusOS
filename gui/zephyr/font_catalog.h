/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Read the font catalog's descriptions from the resource volumes for the resource worker
 * (docs/architecture/text-fonts.md, "Reading the catalog on the resource worker"). The catalog
 * and the resolver of gui/fonts/ are pure; this is the one place that reads their inputs, and
 * it reads them through Zephyr's file system directly: the merged listing of sysfs.c does not
 * say which volume a name came from, and an S: lookup falls back to /sys one file at a time,
 * which would make a family out of the files of two volumes. This header needs no Zephyr.
 */
#ifndef GUI_ZEPHYR_FONT_CATALOG_H
#define GUI_ZEPHYR_FONT_CATALOG_H

#include "fonts/fonts.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What font_catalog_read() came to */
enum font_catalog_status {
	/* *catalog is the caller's, to give to fonts_catalog_destroy() */
	FONT_CATALOG_READY = 0,
	/* No catalog; *error says why and where */
	FONT_CATALOG_FAILED,
	/* No catalog: cancelled() said to stop. *error is clear and nothing read is kept */
	FONT_CATALOG_CANCELLED,
};

/* Why there is no catalog. It is the caller's: nothing in it refers to the arguments */
struct font_catalog_error {
	/* FONTS_MEMORY when the allocator failed, FONTS_VALUE when an argument is invalid,
	 * FONTS_MISSING when a directory or file that the selection needs could not be opened or
	 * read (reason says why), FONTS_LIMIT when one is beyond the catalog's bounds, and
	 * otherwise the parser's reason for a malformed description */
	enum fonts_error error;
	/* The file system's reason, a negative errno, when a lookup or read failed; else 0 */
	int reason;
	/* The line of the description at fault, from 1; 0 for a whole file or directory */
	uint32_t line;
	/* The logical path of the file or directory at fault, S:fonts/... or
	 * S:faces/<id>/fonts/...; empty when no one path is at fault */
	char path[FONTS_PATH];
};

typedef bool (*font_catalog_cancelled_fn)(void *context);

/*
 * Read the catalog of the staged resources of one revision for the font files.
 *
 * face is the id of the face the selection is for, or NULL: one name, a directory of faces/.
 * The face's own families come first, then those of /user/fonts/, then those of /sys/fonts/:
 * a family of a higher directory replaces the lower one whole, and only the chosen description
 * of a family is read. A directory of /sys, or of the face's directory on /sys, without
 * family.txt is no family; a directory of /user without it fails the read.
 * /user/fonts/stack.txt and /user/fonts/styles.txt each replace the system's file whole, each
 * on its own, and a file so replaced is not opened. The system's files that /user did not
 * replace must be there. A file or directory of /user that is not there makes no difference;
 * one that is there but cannot be read or parsed fails the read, the system's not used in its
 * place. A build that does not read overrides (resources/path.h) looks at nothing of /user.
 * packs are the staged language packs, borrowed for the call only, highest precedence
 * first; an invalid face, pack array or count fails the read before anything is allocated or
 * read.
 *
 * Everything is taken from mem, whose free releases it, and nothing more is read or allocated
 * once cancelled(context) says to stop: that is asked during the traversal, between the reads
 * of a file and before the catalog is handed over. The reader is synchronous, keeps no state
 * between calls and fits the resource worker's stack.
 *
 * On FONT_CATALOG_READY *catalog is the caller's, to free with fonts_catalog_destroy(); on
 * FONT_CATALOG_FAILED *catalog is NULL, whatever it held, and *error, when given, says why; on
 * FONT_CATALOG_CANCELLED *catalog is NULL and *error is clear.
 */
enum font_catalog_status font_catalog_read(uint32_t revision, const char *face,
					   const struct fonts_pack *packs, size_t pack_count,
					   const struct fonts_memory *mem,
					   font_catalog_cancelled_fn cancelled, void *context,
					   struct fonts_catalog **catalog,
					   struct font_catalog_error *error);

/*
 * Whether /user has a directory of families, its own or the face's when one is given, or one that
 * could not be looked up; never in a build that does not read overrides. Without one no file of the
 * catalog's is /user's, and nothing has to be asked of font_catalog_member() until the resources
 * change. Reads nothing.
 */
bool font_catalog_user(const char *face);

/*
 * The volume rule of the selection above, for one file of a list the catalog resolved, given
 * as the catalog names it: S:fonts/<family>/<file> or S:faces/<face>/fonts/<family>/<file>.
 * A family of /user replaces the family of the system image of the same id whole, so each of
 * its files comes from /user, and one missing there is FONTS_MISSING even where the system
 * image has a file of that name: a reader that opens files by path alone would fall back to
 * it, so it asks this first. The family is /user's when its directory there holds family.txt.
 * FONTS_OK for any file that may be opened by path like another, and what a lookup that
 * failed otherwise says. Reads nothing; a /user that is not mounted holds no family.
 */
enum fonts_error font_catalog_member(const char *path);

#endif /* GUI_ZEPHYR_FONT_CATALOG_H */
