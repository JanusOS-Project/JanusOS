/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Asynchronous watch face catalog and face.txt parser. Private to watchface/;
 * GUI thread only.
 */
#ifndef GUI_WATCHFACE_CATALOG_H
#define GUI_WATCHFACE_CATALOG_H

#include "gui/face.h"
#include "watchface/watchface.h"

#include <stdbool.h>
#include <stddef.h>

#define WF_TITLE_LEN 48
#define WF_DIR_LEN   (sizeof("S:faces/") + WF_NAME_LEN + 1)
#define WF_PATH_LEN  (WF_DIR_LEN + sizeof("face.xml"))

struct face_meta {
	char name[WF_NAME_LEN];
	/* "S:faces/<name>/" */
	char dir[WF_DIR_LEN];
	/* face.txt has a mistake: the face is not used */
	bool bad;
	/* Its name, in the language in use if face.txt has one for it */
	char title[WF_TITLE_LEN];
	bool title_in_lang;
	/* Where the picker lists it, lowest first; INT_MAX, last, if face.txt does not say */
	int order;
	size_t noption;
	/* How many values each option has */
	size_t nvalue[WF_MAX_OPTIONS];
	size_t nslot;
	struct {
		/* The thing shown until another is chosen, an index into the things */
		int def;
		/* What it may show, by index; nthing 0 until face.txt says, which is all of them */
		int thing[WF_MAX_THINGS];
		size_t nthing;
	} slot[WF_MAX_SLOTS];
	struct wf_look look[WF_MAX_THINGS];
};

/* Whether name is a valid face directory name (no hidden dirs, slashes, or "use"). */
bool face_name_ok(const char *name);

/* Parse mutable face.txt contents in place into m. Returns true if valid. */
bool face_meta_parse(struct face_meta *m, const char *name, char *text);

/* Parse staged face.txt bytes held by preload owner into m. Returns true if valid. */
bool face_meta_parse_staged(struct face_meta *m, const char *name, const void *owner);

/*
 * Advance asynchronous catalog loading. Stages S:faces and each face.txt on the
 * resource worker and publishes the sorted list atomically once complete.
 * Returns -1 while loading or waiting for a worker slot, 0 when ready or stopped.
 */
int catalog_load(void);

/* Cancel any in-flight catalog load and release all preload leases. Keeps published list. */
void catalog_cancel(void);

/* True once at least one complete catalog has been published. */
bool catalog_ready(void);

/* True when the published catalog matches the current language and resource revision. */
bool catalog_current(void);

/* Published catalog inspection (non-blocking). */
size_t catalog_count(void);
const struct gui_face_info *catalog_at(size_t index);
const struct face_meta *catalog_meta(const char *name);
bool catalog_contains(const char *name);
unsigned int catalog_reads(void);

#endif /* GUI_WATCHFACE_CATALOG_H */
