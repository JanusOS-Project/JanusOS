/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Request resources and observe the staging budget from the GUI.
 */
/**
 * @file
 * @brief Asynchronous resource requests for GUI owners.
 */
#ifndef GUI_PRELOAD_H
#define GUI_PRELOAD_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

/** GUI thread only. One immutable S: resource and its direct XML dependencies
 * per identity. Repeated calls poll. Changing the path, resource revision or
 * language supersedes the old request on the next poll. No callback keeps a
 * pointer to the owner. */
enum gui_load {
	GUI_LOAD_FAILED = -1,
	GUI_LOADING,
	GUI_READY
};
/** Immutable subdirectory entry borrowed until gui_preload_release(owner). */
struct gui_folder {
	struct gui_folder *next;
	char name[];
};
/**
 * @brief Request a resource or poll an existing request.
 *
 * A request that fails only because the staging budget is full is tried once more, still
 * GUI_LOADING, when memory staged for idle fonts or for pages to come can be released first.
 * What the text of the language needs of a font is read once and shared: a request whose glyphs
 * are there reads none, and does not wait for one that has some to read.
 * @param owner Stable request identity.
 * @param path Logical S: resource path.
 * @return Loading, ready or failed. Release the request after either result.
 */
enum gui_load gui_preload(const void *owner, const char *path);
/**
 * @brief Request a merged subdirectory listing or poll an existing request.
 * @param owner Stable request identity.
 * @param path Logical S: directory path.
 * @param out Receives the head of the folder list when GUI_READY, else NULL.
 *            Borrowed until gui_preload_release(owner).
 * @return Loading, ready or failed. Release the request after either result.
 */
enum gui_load gui_preload_folders(const void *owner, const char *path,
				  const struct gui_folder **out);
/**
 * @brief Borrow staged bytes of a completed non-streamed file request.
 * @param owner Identity previously passed to gui_preload() that returned GUI_READY.
 * @param size Optional byte length output, excluding the trailing NUL.
 * @return NUL-terminated staged bytes valid until gui_preload_release(owner),
 *         or NULL when no complete staged file exists for @p owner.
 */
const char *gui_preload_data(const void *owner, size_t *size);
/**
 * @brief Cancel work and drop a request. Existing readers retain their files.
 * @param owner Identity previously passed to gui_preload().
 */
void gui_preload_release(const void *owner);
/**
 * @brief From now on, have the glyphs of the language's packs read before a page needs them.
 *
 * GUI thread, once, when the first page is up. The fonts of all text styles are staged with what
 * the text of the packs needs of them, in the background: now, and again after each change of the
 * language or of the resources. Pages wait for none of it but what they need themselves, and
 * nothing is released to make room for it.
 */
void gui_preload_ahead(void);
/**
 * @brief Get the reason for a completed, failed request before releasing it.
 *
 * A request that failed because staging was full, even after memory held elsewhere was
 * released and it was tried again, reports "staging budget exceeded".
 * @param owner Identity passed to gui_preload().
 * @param line Optional XML line output, zero for a file or dependency error.
 * @return Static diagnostic or NULL when there is no failed request.
 */
const char *gui_preload_error(const void *owner, uint32_t *line);
/** Cumulative staging counters and current and peak usage in bytes. */
struct gui_preload_stats {
	size_t used, peak;
	/**
	 * Number of live slots, including those still loading or being reclaimed, and of the
	 * work still pending: slots not yet ready, and staged files the GUI thread released
	 * that the worker has not freed yet.
	 */
	unsigned live, pending;
	uint32_t queued, hits, cancelled, failures, fallback;
	uint32_t glyph_reads, glyph_errors, glyph_evictions;
	/** Outlines read from the flash for the text of pages and packs, which all pages share.
	 * Opening a page again reads none. */
	uint32_t outlines_read;
	/** How often all glyphs of a language have been read ahead, see gui_preload_ahead(). */
	uint32_t ahead;
	/** Requests submitted again after a budget failure, as others had made room. */
	uint32_t retries;
	/** Font catalogs read from the volumes. Opening a page again reads none. */
	uint32_t catalog_reads;
	/** Bytes of the font catalogs kept for the next pages, at most two. Not part of @c used. */
	size_t catalog_bytes;
};
/**
 * @brief Copy a consistent snapshot of staging statistics.
 * @param out Caller-provided destination.
 */
void gui_preload_stats(struct gui_preload_stats *out);
/**
 * @brief Tell whether the resource worker has finished all the work it was given.
 *
 * That is every request it is reading, every cancellation and release it has to clear, every
 * staged file the GUI thread handed it to free and every glyph read queued for it. Work that
 * waits for the GUI thread does not count: a ready request its owner has not polled yet, a
 * request cleared for a resubmission after a budget failure and a glyph read finished but not
 * yet collected. A caller on the GUI thread can therefore wait for it without running the GUI
 * thread. Read under the same interrupt lock as gui_preload_stats().
 *
 * @return true when nothing is left with the worker, false while anything is.
 */
bool gui_preload_settled(void);
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
#include <stdbool.h>

/** Maximum path buffer length stored in ledger entries, including NUL. */
#define GUI_PRELOAD_LEDGER_PATH_MAX 64
/** Maximum number of staged files one request references. */
#define GUI_PRELOAD_LEDGER_MAX_FILES 16
/** Maximum number of concurrent request slots in the preload table. */
#define GUI_PRELOAD_LEDGER_MAX_SLOTS 13
/** Upper bound on live staged files: every reference of every slot distinct. */
#define GUI_PRELOAD_LEDGER_MAX_ENTRIES (GUI_PRELOAD_LEDGER_MAX_SLOTS * GUI_PRELOAD_LEDGER_MAX_FILES)

/** Request slot lifecycle state observed in a ledger snapshot. */
enum gui_preload_phase {
	GUI_PRELOAD_FREE,
	GUI_PRELOAD_READING,
	GUI_PRELOAD_CANCELLED,
	GUI_PRELOAD_READY,
	GUI_PRELOAD_REAP,
	/** Cleared after a budget failure, waiting to be submitted again. */
	GUI_PRELOAD_AGAIN,
};

/**
 * One staged file revision. A file shared by several requests appears once,
 * with the bytes it holds for all of them.
 */
struct gui_preload_ledger_file {
	char path[GUI_PRELOAD_LEDGER_PATH_MAX];
	uint32_t length;
	unsigned revision;
	/** References held by requests, request leases, entry leases, outline sets and queued
	 * glyph reads. */
	unsigned refs;
	/** Entry leases among @c refs: font backings that keep the file without a request. */
	unsigned leases;
	/** False for a request's own file and a promoted font, which no other request uses. */
	bool shared;
	bool missing;
	/** Bytes of the entry structure itself. */
	size_t struct_bytes;
	/** Bytes of the immutable prefix buffer (prefix + 1). */
	size_t prefix_bytes;
	/** Bytes of its outline sets, the shared outlines of the text of pages and packs. */
	size_t set_bytes;
	/** Bytes of dynamic, evictable outlines. */
	size_t recent_outline_bytes;
	/** Its outline sets, and those of them that no request uses. */
	unsigned set_count, idle_sets;
	/** The outlines in these sets, and how many of them have been read. */
	unsigned outlines, loaded;
	unsigned recent_count;
};

/** Bytes a live request holds itself, and the staged files it references. */
struct gui_preload_ledger_entry {
	char path[GUI_PRELOAD_LEDGER_PATH_MAX];
	enum gui_preload_phase phase;
	unsigned revision;
	unsigned readers;
	unsigned file_count;
	bool failed;
	bool directory;
	/** Bytes of this request's references to staged files. */
	size_t file_struct_bytes;
	/** Bytes held by XML parser and document allocations for this request. */
	size_t parser_bytes;
	/** Bytes held by directory listing entries for this request. */
	size_t folder_bytes;
	/** Bytes of the list of the outlines its text needs, while an outline set is chosen. */
	size_t wanted_bytes;
	/** Bytes held by the font catalog being read for this page: 0 once it is read, and kept. */
	size_t catalog_bytes;
	/** Bytes of the resolved font lists a version 2 page keeps until it is discarded. */
	size_t font_list_bytes;
	/** Index in the file table of each referenced file, or -1 if it was not copied. */
	int files[GUI_PRELOAD_LEDGER_MAX_FILES];
};

/** Aggregate statistics captured atomically with the ledger entries. */
struct gui_preload_ledger_summary {
	struct gui_preload_stats stats;
	/** Bytes reserved without a slot owner (expected to be zero). */
	size_t unattributed_bytes;
	/** Total number of live slots at snapshot time (may exceed caller capacity). */
	unsigned total_live;
	/** Staged files copied into the file table. */
	unsigned file_count;
	/** Staged files alive at snapshot time (may exceed the table). */
	unsigned total_files;
};

/**
 * @brief Copy a consistent snapshot of live requests and staged files.
 *
 * Captured under the same interrupt lock as gui_preload_stats(). Each live slot
 * (phase != GUI_PRELOAD_FREE) is copied into @p out up to @p max entries, and
 * each staged file once into @p files up to @p max_files. The bytes of all
 * files, all requests and the unattributed bytes add up to stats.used.
 *
 * @param out Destination array for live request entries (may be NULL if @p max is 0).
 * @param max Capacity of @p out in entries.
 * @param files Destination array for staged files (may be NULL if @p max_files is 0).
 * @param max_files Capacity of @p files, at most GUI_PRELOAD_LEDGER_MAX_ENTRIES needed.
 * @param summary Optional consistent statistics and totals output.
 * @return Number of request entries written into @p out (at most @p max).
 */
int gui_preload_ledger(struct gui_preload_ledger_entry *out, size_t max,
		       struct gui_preload_ledger_file *files, size_t max_files,
		       struct gui_preload_ledger_summary *summary);
/**
 * @brief Take what is left of the budget, for a test of what follows when it is short.
 *
 * GUI thread only. The bytes come from the heap as those of staged files do, and count as
 * unattributed ones. What an earlier call took is given back first.
 * @param leave Bytes of the budget to leave to the pages, SIZE_MAX for all of them.
 * @return false when the heap does not have as many, and none are taken.
 */
bool gui_preload_hold(size_t leave);
#endif
#endif
