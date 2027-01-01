/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Preload leases and deferred font reads within the GUI backend.
 */
#ifndef GUI_ZEPHYR_PRELOAD_H
#define GUI_ZEPHYR_PRELOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* A .ttf larger than this many bytes is staged as its index, outlines read on demand, when
 * stage_font_layout() accepts its first 1,024 bytes (CONFIG_JANUS_STAGE_FONT_KB) */
#define STAGE_FONT_THRESHOLD (CONFIG_JANUS_STAGE_FONT_KB * 1024u)
bool stage_font_layout(const uint8_t *p, unsigned n);
/*
 * A lease on one staged file. There are two kinds, both closed with
 * stage_close():
 *
 * - A request lease, from stage_open() and stage_document(), holds one
 *   request and the shared file. The request keeps its document, the
 *   outline sets its text needs and its slot until the last of its leases
 *   closes, even after its owner releases or cancels it.
 * - An entry lease, from stage_open_entry() and stage_promote(), holds
 *   the staged file revision only: its prefix, its handle and whatever
 *   outlines its sets and the recent list have. It keeps no request, no
 *   document, no slot and no set. An outline in none of them is read
 *   through stage_glyph() like any dynamic text. Font backings use
 *   it, so a shared font face can outlive the page that staged its file.
 *
 * Leases on the same path and revision share the bytes behind them.
 * Only the GUI thread takes and closes leases. The worker frees a file
 * and closes its handle when its last reference goes. When closing an
 * entry lease or a glyph transfer would drop the last reference, the GUI
 * thread hands that final release to the worker instead.
 */
struct staged_file;
struct staged_entry;
struct fs_file_t;
/* GUI thread. On GUI_READY *out is an entry lease on a private entry
 * that owns the former direct handle. */
int stage_promote(const void *owner, const char *path, struct fs_file_t *handle, off_t size,
		  struct staged_file **out);
int stage_retry(void);
uint32_t stage_delay(uint32_t idle);
/*
 * GUI thread. Register what releases memory staged outside requests, and
 * get the previous callback back. A request that fails only because a
 * staging reservation did not fit the budget or the heap is submitted again on the
 * owner's next poll if another request has made room meanwhile. If none
 * has, the GUI thread calls this, once for a request, and submits it
 * again if it returns true, as something was released. The owner sees
 * GUI_LOADING until the last try ends, and a failure of that is reported
 * with the "staging budget exceeded" diagnostic. The font manager
 * registers the trimming of idle faces and of outline sets nobody uses.
 */
typedef bool (*stage_reclaim_fn)(void);
stage_reclaim_fn stage_set_reclaim(stage_reclaim_fn fn);
/* GUI thread. Let go of the outline sets that no request uses, which are kept
 * for the pages to come, and of the files that nothing else keeps: true if there
 * was one. The next page that needs one reads it from the flash again. */
bool stage_trim(void);
/* GUI thread. A request lease on a ready request's file, or NULL. A
 * missing optional file sets *length to -ENOENT. Any request staging the
 * file at that revision serves, whatever its language. */
struct staged_file *stage_open(const char *path, unsigned revision, off_t *length);
/* GUI thread. Like stage_open() but returns an entry lease. */
struct staged_file *stage_open_entry(const char *path, unsigned revision, off_t *length);
ssize_t stage_read(struct staged_file *file, off_t pos, void *buf, uint32_t len);
void stage_close(struct staged_file *file);
/* The shared staged revision behind a lease, or NULL without one. Two
 * leases on the same path and revision return the same entry whichever
 * kind they are and whichever request they came from. A promoted font
 * has an entry of its own. */
const struct staged_entry *stage_entry(const struct staged_file *file);
struct ui_document;

/* One font of a resolved list of a Janus Page: a file the worker staged as a
 * shared dependency, by its S: path, at size pixels. */
struct stage_font_face {
	const char *path;
	uint16_t size;
};

/*
 * What names a font list of a page. A Font and a text style may go by the same name,
 * a <Font id="title"> and textStyle="title": they are two lists, each of its kind, and a list
 * of one kind never answers for a name of the other.
 */
enum stage_font_kind {
	/* The list of a <Font> of the page, named by its id: the font the Font declares, by a
	 * family or by a text style, with the size the Font gives */
	STAGE_FONT_LIST_FONT,
	/* The list of a text style the page names, named by the style; the root's default is one */
	STAGE_FONT_LIST_STYLE,
};

/*
 * A font list the resource worker resolved for a page with the font catalog, the
 * page's revision and the request's language. The lists are in document order: one for each
 * Font of the page, named by its id (STAGE_FONT_LIST_FONT), and one for each distinct text
 * style the page names, named by the style (STAGE_FONT_LIST_STYLE), the root's own text style
 * first where it names one. Where the root names neither a text style nor a font and no text
 * style list is named body, the default style body comes last as a text style list; a page
 * may name none at all. The files are in the order the text is tried: line_height is the
 * style's minimum line pitch in pixels and letter_spacing its letter spacing in pixels, both 0
 * where the style sets none.
 *
 * The lists belong to the request and are immutable once it is READY. The worker sets kind,
 * like every field, while it prepares the request; the GUI thread reads it through a lease,
 * from READY until the lease closes, and never writes it. A plan borrows the lists through its
 * request lease until that closes. A font face built from a list opens its files with
 * stage_open_entry(), an entry lease, as any font backing does; the list itself keeps no file.
 */
struct stage_font_list {
	/* STAGE_FONT_LIST_FONT, with name the Font's id, or STAGE_FONT_LIST_STYLE, with name the
	 * style */
	enum stage_font_kind kind;
	const char *name;
	const struct stage_font_face *faces;
	uint8_t count;
	uint16_t line_height;
	int16_t letter_spacing;
};

/*
 * GUI thread. The font lists of the request a request lease holds, in the order above, with
 * their number in *count: none, NULL and 0, for a page that resolves none, or an entry lease,
 * which holds no request. Borrowed until stage_close(lease); never modified afterwards. Opens
 * nothing.
 */
const struct stage_font_list *stage_fonts(const struct staged_file *lease, unsigned *count);
/*
 * GUI thread. Borrow the validated main document of a ready request for
 * path at revision, staged in the current text_language() (English until
 * one is set), for a new plan. A language change keeps the revision, but
 * each request holds its own language's packs and outlines, so requests
 * in another language, failed ones and those without a document are
 * skipped and the search goes on. A request whose owner has gone serves
 * while a lease still holds it. On success *lease is a request lease that
 * stage_close(*lease) releases; it keeps the document even if the request
 * is cancelled or the language changes again. Otherwise returns NULL with
 * *lease NULL, and the caller stages the page again. Opens no file.
 */
const struct ui_document *stage_document(const char *path, unsigned revision,
					 struct staged_file **lease);

/* Probe a code point before entering TinyTTF. A miss queues the outline
 * and returns immediately. Completed reads are adopted between frames.
 * A queued read holds a reference to the file, never a request. Control
 * characters, which TinyTTF answers without the file, are always ready. */
uint32_t stage_epoch(const struct staged_file *file);
int stage_glyph(struct staged_file *file, uint32_t cp);
bool stage_collect(void);
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
/* Diagnostic: the file range of a code point's outline in a streamed
 * font, from the staged index. False for a whole file or no glyph. */
bool stage_glyph_range(const struct staged_file *file, uint32_t cp, uint32_t *start, uint32_t *end);
#endif
#endif
