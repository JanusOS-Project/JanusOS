// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Stage immutable resource revisions and queue glyph outline reads.
 */
#include "zephyr/preload.h"
#include "zephyr/sysfs.h"
#include "gui/preload.h"
#include "loader/source/ui.h"
#include "gui/gui.h"
#include "text/text.h"
#include "osal/osal.h"
#include "osal/log.h"
#include "resources/path.h"
#include "fonts/fonts.h"
#include "zephyr/font_catalog.h"
#include "trace/ui.h"
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

#define LIMIT	   (CONFIG_JANUS_PRELOAD_KB * 1024u)
#define PATH_BYTES (LV_FS_MAX_PATH_LENGTH + 1)
#define SLOT_COUNT 12
#define MAX_FILES  16

/* Ledger attribution of a reservation. Without the ledger the counter
 * fields do not exist and every attribution compiles to NULL. */
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
#define COUNTER(p) (p)
#else
#define COUNTER(p) NULL
#endif

/* Ownership passes from the GUI to one file worker and back via phase.
 * Only the GUI can attach readers. A cancelled operation drains on the
 * worker before the slot becomes reusable. AGAIN is a slot the worker has
 * cleared after a budget failure: it keeps its owner, path and revision,
 * and the GUI thread submits it once more on the owner's next poll. */
enum phase {
	FREE,
	READING,
	CANCELLED,
	READY,
	REAP,
	AGAIN
};
/* An exact glyf range. A fixed outline sits in its entry's set sorted by
 * file offset and counts the published requests that pinned it. Dynamic
 * text uses a separate, evictable recent list that records bursts. */
struct outline {
	struct outline *next;
	uint32_t offset, size;
	union {
		uint32_t seen; /* recent list: burst of the last use */
		uint32_t pins; /* fixed set: published requests that need it */
	};
	uint8_t bytes[];
};

/* A request's reference to an entry, and the handle request leases
 * return. The worker fills mine with outlines it staged for this
 * request's text, sorted by offset. After publication mine lists the
 * shared outlines the request pins, and only the GUI thread touches it.
 * An entry's own self handle has no slot and never pins anything. */
struct staged_file {
	struct request *slot;
	struct staged_entry *entry;
	struct outline **mine;
	unsigned count, capacity;
};

/*
 * One staged revision of a file. Every request that names the same path
 * at the same resource revision shares one entry. A request's own file
 * and a promoted font get a private entry that no other request finds.
 *
 * The worker creates the entry, reads the prefix once and never writes it
 * again. Only the worker uses the file handle. The fixed set and the
 * recent list belong to the GUI thread: requests stage outlines privately
 * and merge them when the GUI first observes them READY. References come
 * from requests, request leases, entry leases and queued glyph reads. The
 * worker frees the entry when the last one goes, so no GUI read of it can
 * be in progress. The GUI thread never drops the last reference itself:
 * it links the entry on the reclaim list for the worker.
 */
struct staged_entry {
	struct staged_entry *next;
	/* Reclaim list link, under the IRQ lock, while the worker owes this
	 * entry its final put. */
	struct staged_entry *dropped;
	atomic_uint refs;
	unsigned revision;
	/* GUI thread: open entry leases, each also counted in refs. */
	unsigned leases;
	/* The handle every entry lease returns: no slot and no pins. */
	struct staged_file self;
	bool shared, loaded, opened, missing;
	struct fs_file_t handle;
	uint32_t length, prefix;
	uint8_t *data;
	struct outline **fixed;
	unsigned used, capacity;
	struct outline *recent;
	unsigned nrecent;
	uint32_t failed_at, epoch, last_miss, burst;
	bool failed;
	unsigned protected_count, queued;
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	size_t prefix_bytes;
	size_t fixed_array_bytes;
	size_t fixed_outline_bytes;
	size_t recent_outline_bytes;
	unsigned fixed_count;
	unsigned recent_count;
#endif
	char path[PATH_BYTES];
};

struct request {
	atomic_int phase;
	const void *owner;
	osal_work_t job;
	unsigned revision, readers, count;
	bool failed, directory;
	/* Worker, read by the GUI after READY: a reservation for this request
	 * did not fit the staging budget. File, parse and cancellation
	 * failures leave it clear. */
	bool over_budget;
	/* GUI thread: idle faces were trimmed for it, which is done once. */
	bool trimmed;
	/* GUI thread: how often others had made room as it was submitted. */
	unsigned room;
	/* GUI thread: the log has it that it did not fit, however often its owner asks. */
	bool told;
	/* Set by the GUI before it hands a failed slot to the worker to clear:
	 * the worker leaves it AGAIN instead of FREE. */
	atomic_bool resubmit;
	/* GUI thread: the private outlines were merged into the entries. */
	bool published;
	struct gui_folder *folders;
	struct ui_document *doc;
	struct ui_diagnostic diagnostic;
	struct fs_file_t original;
	off_t direct_size;
	/* Worker: the font lists of a version 2 page, resolved once its document is
	 * parsed, and why that failed otherwise; FONTS_OK while it did not. */
	struct stage_font_list *fonts;
	size_t font_bytes;
	unsigned font_count;
	enum fonts_error font_error;
	uint32_t font_line;
#ifdef CONFIG_JANUS_GUI_PROFILE
	/* When it was handed to the worker, on the trace's clock */
	uint32_t asked;
#endif
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	size_t parser_bytes;
	size_t folder_bytes;
	size_t private_outline_bytes;
	unsigned private_count;
	size_t pin_array_bytes;
	size_t catalog_bytes;
	size_t font_list_bytes;
#endif
	char language[8];
	char path[PATH_BYTES];
	struct staged_file *files[MAX_FILES];
};

static struct request slots[SLOT_COUNT];
/* Linked and unlinked by the worker only, under the IRQ lock for the
 * ledger. */
static struct staged_entry *entries;
/* Entries whose last reference the GUI thread handed to the worker, and
 * the work item that drains them. Created with the queue. reclaiming
 * counts hand-overs the worker has not finished, under the IRQ lock, and
 * is reported as pending work. */
static struct staged_entry *dropped;
static osal_work_t reclaim;
static unsigned reclaiming;
/* GUI thread: releases memory held outside requests, such as idle font
 * faces, when a request failed for lack of budget. */
static stage_reclaim_fn releaser;
/* The request the worker is preparing, and the worker's thread, so that a
 * budget refusal on that thread marks it. */
static struct request *preparing;
static k_tid_t preparing_thread;
static osal_workq_t queue;
static struct gui_preload_stats stats;
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
static struct request *active_parser;
static struct request *active_catalog;
static size_t unattributed_bytes;

static enum gui_preload_phase map_phase(int phase)
{
	switch (phase) {
	case READING:
		return GUI_PRELOAD_READING;
	case CANCELLED:
		return GUI_PRELOAD_CANCELLED;
	case READY:
		return GUI_PRELOAD_READY;
	case REAP:
		return GUI_PRELOAD_REAP;
	case AGAIN:
		return GUI_PRELOAD_AGAIN;
	default:
		return GUI_PRELOAD_FREE;
	}
}

static int entry_index(const struct staged_entry *e, unsigned limit)
{
	unsigned i = 0;

	for (const struct staged_entry *p = entries; p && i < limit; p = p->next, i++)
		if (p == e)
			return (int)i;
	return -1;
}

int gui_preload_ledger(struct gui_preload_ledger_entry *out, size_t max,
		       struct gui_preload_ledger_file *files, size_t max_files,
		       struct gui_preload_ledger_summary *summary)
{
	osal_irq_state_t key = osal_irq_lock();
	unsigned written = 0, live = 0, pending = 0, copied = 0, total = 0;

	for (const struct staged_entry *e = entries; e; e = e->next, total++) {
		struct gui_preload_ledger_file *ef;

		if (!files || copied >= max_files)
			continue;
		ef = &files[copied++];
		*ef = (struct gui_preload_ledger_file){
			.length = e->length,
			.revision = e->revision,
			.refs = atomic_load(&e->refs),
			.leases = e->leases,
			.shared = e->shared,
			.missing = e->missing,
			.struct_bytes = sizeof(*e),
			.prefix_bytes = e->prefix_bytes,
			.fixed_array_bytes = e->fixed_array_bytes,
			.fixed_outline_bytes = e->fixed_outline_bytes,
			.recent_outline_bytes = e->recent_outline_bytes,
			.fixed_count = e->fixed_count,
			.recent_count = e->recent_count,
		};
		strncpy(ef->path, e->path, sizeof(ef->path) - 1);
		ef->path[sizeof(ef->path) - 1] = '\0';
	}
	for (unsigned i = 0; i < SLOT_COUNT; i++) {
		const struct request *s = &slots[i];
		int phase = atomic_load(&s->phase);
		struct gui_preload_ledger_entry *e;

		if (phase == FREE)
			continue;
		live++;
		if (phase != READY)
			pending++;
		if (!out || written >= max)
			continue;
		e = &out[written++];
		*e = (struct gui_preload_ledger_entry){
			.phase = map_phase(phase),
			.revision = s->revision,
			.readers = s->readers,
			.file_count = MIN(s->count, GUI_PRELOAD_LEDGER_MAX_FILES),
			.failed = s->failed,
			.directory = s->directory,
			.file_struct_bytes = s->count * sizeof(struct staged_file),
			.parser_bytes = s->parser_bytes,
			.folder_bytes = s->folder_bytes,
			.private_outline_bytes = s->private_outline_bytes,
			.private_count = s->private_count,
			.pin_array_bytes = s->pin_array_bytes,
			.catalog_bytes = s->catalog_bytes,
			.font_list_bytes = s->font_list_bytes,
		};
		strncpy(e->path, s->path, sizeof(e->path) - 1);
		e->path[sizeof(e->path) - 1] = '\0';
		for (unsigned k = 0; k < e->file_count; k++)
			e->files[k] = entry_index(s->files[k]->entry, copied);
	}
	if (summary) {
		summary->stats = stats;
		summary->stats.live = live;
		summary->stats.pending = pending + reclaiming;
		summary->unattributed_bytes = unattributed_bytes;
		summary->total_live = live;
		summary->file_count = copied;
		summary->total_files = total;
	}
	osal_irq_unlock(key);
	return (int)written;
}
#endif

void gui_preload_stats(struct gui_preload_stats *out)
{
	osal_irq_state_t key = osal_irq_lock();
	*out = stats;
	for (unsigned i = 0; i < SLOT_COUNT; ++i) {
		int phase = atomic_load(&slots[i].phase);
		out->live += phase != FREE;
		out->pending += phase != FREE && phase != READY;
	}
	out->pending += reclaiming;
	osal_irq_unlock(key);
}

/* The worker and the GUI thread both reserve staged bytes: files,
 * glyphs and parser allocations. Work items are separately accounted by
 * the OSAL allocator. Callers hold the IRQ lock. */
static bool take(size_t size)
{
	if (size > LIMIT - stats.used)
		return false;
	stats.used += size;
	stats.peak = MAX(stats.used, stats.peak);
	return true;
}

/* A reservation did not fit the budget. On the worker, while it prepares a
 * request, mark that request: the GUI thread may make room and submit it
 * again. A refusal on the GUI thread or for a glyph read marks nothing. */
static void refused(size_t size)
{
	if (preparing && preparing_thread == k_current_get()) {
		LOG_INF("%s needs %u bytes more with %u in use", preparing->path, (unsigned)size,
			(unsigned)stats.used);
		preparing->over_budget = true;
		return;
	}
	LOG_WRN("staging needs %u bytes with %u in use", (unsigned)size, (unsigned)stats.used);
}

/* Check the budget again under the lock so the two threads cannot
 * overshoot it together. */
static void *reserve(size_t size, size_t *counter, unsigned *count)
{
	void *p;
	osal_irq_state_t key;
	bool fits;

	if (size > LIMIT - stats.used)
		goto full;
	p = osal_malloc(size);
	if (!p)
		return NULL;
	key = osal_irq_lock();
	fits = take(size);
	if (fits && counter)
		*counter += size;
	if (fits && count)
		(*count)++;
	osal_irq_unlock(key);
	if (fits)
		return p;
	osal_free(p);
full:
	refused(size);
	return NULL;
}

static void release(void *p, size_t size, size_t *counter, unsigned *count)
{
	osal_irq_state_t key;

	if (!p)
		return;
	osal_free(p);
	key = osal_irq_lock();
	stats.used -= size;
	if (counter)
		*counter -= size;
	if (count)
		(*count)--;
	osal_irq_unlock(key);
}

#define RESERVE(size, counter, count)	 reserve((size), COUNTER(counter), COUNTER(count))
#define RELEASE(p, size, counter, count) release((p), (size), COUNTER(counter), COUNTER(count))

#ifdef CONFIG_JANUS_PRELOAD_LEDGER
/* Reattribute bytes whose owner changes without a new allocation. */
static void move_acct(size_t size, size_t *from, unsigned *from_count, size_t *to,
		      unsigned *to_count)
{
	osal_irq_state_t key = osal_irq_lock();

	*from -= size;
	(*from_count)--;
	*to += size;
	(*to_count)++;
	osal_irq_unlock(key);
}
#define MOVE(size, from, from_count, to, to_count) \
	move_acct((size), (from), (from_count), (to), (to_count))

bool gui_preload_hold(size_t leave)
{
	static void *held;
	static size_t size;

	release(held, size, &unattributed_bytes, NULL);
	size = LIMIT - stats.used;
	size -= MIN(size, leave);
	held = size ? reserve(size, &unattributed_bytes, NULL) : NULL;
	return held || !size;
}
#else
#define MOVE(size, from, from_count, to, to_count) ((void)0)
#endif

/* Worker only. Create an entry holding its creator's reference. It is
 * linked and charged under one lock so a ledger snapshot balances. */
static struct staged_entry *entry_new(const char *path, unsigned revision, bool shared)
{
	struct staged_entry *e = osal_malloc(sizeof(*e));
	osal_irq_state_t key;
	bool fits;

	if (!e)
		return NULL;
	memset(e, 0, sizeof(*e));
	atomic_init(&e->refs, 1);
	e->self.entry = e;
	e->revision = revision;
	e->shared = shared;
	strcpy(e->path, path);
	key = osal_irq_lock();
	fits = take(sizeof(*e));
	if (fits) {
		e->next = entries;
		entries = e;
	}
	osal_irq_unlock(key);
	if (fits)
		return e;
	refused(sizeof(*e));
	osal_free(e);
	return NULL;
}

/* Worker only. A failed or cancelled load leaves an entry that is not
 * loaded. It is never shared and goes with its creator. */
static struct staged_entry *entry_find(const char *path, unsigned revision)
{
	for (struct staged_entry *e = entries; e; e = e->next)
		if (e->shared && e->loaded && e->revision == revision && !strcmp(e->path, path))
			return e;
	return NULL;
}

/* Worker only. Drop one reference: a request's, or one the GUI thread
 * handed over through the reclaim list. The last one frees the outlines,
 * which by then no request pins and no lease or transfer can read, and
 * closes the handle on the thread that owns it. */
static void entry_put(struct staged_entry *e)
{
	struct staged_entry **link = &entries;
	osal_irq_state_t key;

	if (atomic_fetch_sub(&e->refs, 1) != 1)
		return;
	while (e->recent) {
		struct outline *o = e->recent;

		e->recent = o->next;
		RELEASE(o, sizeof(*o) + o->size, &e->recent_outline_bytes, &e->recent_count);
	}
	for (unsigned i = 0; i < e->used; i++) {
		struct outline *o = e->fixed[i];

		RELEASE(o, sizeof(*o) + o->size, &e->fixed_outline_bytes, &e->fixed_count);
	}
	RELEASE(e->fixed, e->capacity * sizeof(*e->fixed), &e->fixed_array_bytes, NULL);
	if (e->opened)
		fs_close(&e->handle);
	RELEASE(e->data, e->prefix + 1, &e->prefix_bytes, NULL);
	key = osal_irq_lock();
	while (*link && *link != e)
		link = &(*link)->next;
	if (*link)
		*link = e->next;
	stats.used -= sizeof(*e);
	osal_irq_unlock(key);
	osal_free(e);
}

/* Worker. Make the final puts the GUI thread handed over. */
static void reclaim_entries(void *unused)
{
	(void)unused;
	for (;;) {
		osal_irq_state_t key = osal_irq_lock();
		struct staged_entry *e = dropped;

		if (e)
			dropped = e->dropped;
		osal_irq_unlock(key);
		if (!e)
			return;
		e->dropped = NULL;
		entry_put(e);
		key = osal_irq_lock();
		reclaiming--;
		osal_irq_unlock(key);
	}
}

/*
 * GUI thread. Drop a reference that is not a request's: an entry lease or
 * a finished glyph transfer. Any other holder may let go concurrently on
 * the worker, so decrement only while another reference remains. The
 * last one goes to the worker, which frees the entry and closes its
 * handle. A worker that takes a new reference first only delays that.
 */
static void entry_drop(struct staged_entry *e)
{
	unsigned refs = atomic_load(&e->refs);
	osal_irq_state_t key;

	while (refs > 1)
		if (atomic_compare_exchange_weak(&e->refs, &refs, refs - 1))
			return;
	key = osal_irq_lock();
	e->dropped = dropped;
	dropped = e;
	reclaiming++;
	osal_irq_unlock(key);
	/* Created with the queue, before any entry existed. */
	osal_work_submit(reclaim);
}

/* Worker only. The reference owns one entry reference from now on. */
static struct staged_file *ref_new(struct request *s, struct staged_entry *e)
{
	struct staged_file *f = osal_malloc(sizeof(*f));
	osal_irq_state_t key;
	bool fits;

	if (!f)
		return NULL;
	*f = (struct staged_file){ .slot = s, .entry = e };
	key = osal_irq_lock();
	fits = take(sizeof(*f));
	if (fits)
		s->files[s->count++] = f;
	osal_irq_unlock(key);
	if (fits)
		return f;
	refused(sizeof(*f));
	osal_free(f);
	return NULL;
}

/* Worker only. Drop the request's last reference. A published request
 * was unpinned by the GUI thread before it was reaped, so mine holds
 * only outlines this request still owns. */
static void ref_free(struct request *s, struct staged_file *f)
{
	osal_irq_state_t key;

	for (unsigned i = 0; i < f->count; i++) {
		struct outline *o = f->mine[i];

		RELEASE(o, sizeof(*o) + o->size, &s->private_outline_bytes, &s->private_count);
	}
	RELEASE(f->mine, f->capacity * sizeof(*f->mine), &s->pin_array_bytes, NULL);
	entry_put(f->entry);
	key = osal_irq_lock();
	s->count--;
	stats.used -= sizeof(*f);
	osal_irq_unlock(key);
	osal_free(f);
}

/* Worker only. Give back all that the request has staged. */
static void unstage(struct request *s)
{
	ui_destroy(s->doc);
	s->doc = NULL;
	while (s->folders) {
		struct gui_folder *f = s->folders;

		s->folders = f->next;
		RELEASE(f, sizeof(*f) + strlen(f->name) + 1, &s->folder_bytes, NULL);
	}
	RELEASE(s->fonts, s->font_bytes, &s->font_list_bytes, NULL);
	s->fonts = NULL;
	s->font_bytes = 0;
	s->font_count = 0;
	while (s->count)
		ref_free(s, s->files[s->count - 1]);
}

static void discard(struct request *s)
{
	if (s->direct_size && !s->count)
		fs_close(&s->original);
	unstage(s);
	s->diagnostic = (struct ui_diagnostic){ 0 };
	s->direct_size = 0;
	s->font_error = FONTS_OK;
	s->font_line = 0;
	atomic_store(&s->phase, atomic_exchange(&s->resubmit, false) ? AGAIN : FREE);
}

/* Worker only: one queue owns every entry's file position. A read for a
 * request stops when that request is cancelled; s is NULL for a glyph
 * read, which holds only the entry. */
static bool read_at(struct staged_entry *e, const struct request *s, uint32_t at, void *dst,
		    uint32_t n)
{
	if (at > e->length || n > e->length - at || fs_seek(&e->handle, at, FS_SEEK_SET))
		return false;
	while (n) {
		unsigned k = MIN(n, 4096);
		uint32_t stamp = ui_trace_begin();
		ssize_t got = fs_read(&e->handle, dst, k);
		ui_trace_end(UI_WORKER_IO, stamp, got > 0 ? got : 0);
		if (got != (ssize_t)k || (s && atomic_load(&s->phase) == CANCELLED))
			return false;
		n -= k;
		dst = (uint8_t *)dst + k;
	}
	return true;
}

/*
 * Worker only. Open the file behind f->path: a path under a resource root
 * on /user first, in a build that reads overrides (resources/path.h). Only
 * -ENOENT there, an absent override or a /user that is not mounted
 * (fs_open() finds no mount point), lets the /sys file stand in. Any other
 * error is the override's own: the open fails, with one warning, rather than
 * quietly loading the file it replaces, and the entry is not missing. Sets
 * missing when the file is absent from both.
 */
static bool open_file(struct staged_entry *f)
{
	char name[PATH_BYTES + 8];
	int rc = -ENOENT;
	off_t n;
	if (resource_overrides() && resource_root(f->path)) {
		snprintf(name, sizeof(name), "/user/%s", f->path);
		fs_file_t_init(&f->handle);
		rc = fs_open(&f->handle, name, FS_O_READ);
		if (rc && rc != -ENOENT) {
			LOG_WRN("%s: cannot open (%d), not using /sys", name, rc);
			return false;
		}
	}
	if (rc) {
		snprintf(name, sizeof(name), "/sys/%s", f->path);
		fs_file_t_init(&f->handle);
		rc = fs_open(&f->handle, name, FS_O_READ);
	}
	if (rc) {
		f->missing = rc == -ENOENT;
		return false;
	}
	f->opened = true;
	if (fs_seek(&f->handle, 0, FS_SEEK_END))
		return false;
	n = fs_tell(&f->handle);
	if (n < 0 || n > 16 * 1024 * 1024)
		return false;
	f->length = n;
	return true;
}

/* Index of the first outline in a sorted array starting after offset. */
static unsigned after(struct outline *const *items, unsigned n, uint32_t offset)
{
	unsigned low = 0, high = n;

	while (low < high) {
		unsigned mid = low + (high - low) / 2;

		if (items[mid]->offset <= offset)
			low = mid + 1;
		else
			high = mid;
	}
	return low;
}

/* GUI thread only, like the fixed set it searches. */
static const struct outline *fixed_at(const struct staged_entry *e, uint32_t offset)
{
	unsigned i = after(e->fixed, e->used, offset);
	const struct outline *o = i ? e->fixed[i - 1] : NULL;

	return o && offset - o->offset < o->size ? o : NULL;
}

/* Worker only. Stage one exact range into the request's private sorted
 * list. The shared fixed set belongs to the GUI thread and is never read
 * here: publication drops ranges it already holds. */
static bool retain(struct staged_file *f, uint32_t start, uint32_t end)
{
	struct request *s = f->slot;
	struct outline *o;
	unsigned i = after(f->mine, f->count, start);

	if (start == end || (i && f->mine[i - 1]->offset == start))
		return true;
	if (f->count == f->capacity) {
		unsigned capacity = f->capacity ? f->capacity * 2 : 32;
		struct outline **items =
			RESERVE(capacity * sizeof(*items), &s->pin_array_bytes, NULL);

		if (!items)
			return false;
		if (f->count)
			memcpy(items, f->mine, f->count * sizeof(*items));
		RELEASE(f->mine, f->capacity * sizeof(*items), &s->pin_array_bytes, NULL);
		f->mine = items;
		f->capacity = capacity;
	}
	o = RESERVE(sizeof(*o) + end - start, &s->private_outline_bytes, &s->private_count);
	if (!o)
		return false;
	o->offset = start;
	o->size = end - start;
	o->pins = 0;
	if (!read_at(f->entry, s, start, o->bytes, o->size)) {
		RELEASE(o, sizeof(*o) + o->size, &s->private_outline_bytes, &s->private_count);
		return false;
	}
	memmove(f->mine + i + 1, f->mine + i, (f->count - i) * sizeof(*f->mine));
	f->mine[i] = o;
	f->count++;
	return true;
}

/* The installed CJK fonts are over 2 MiB each. For TrueType with the
 * directory, cmap and loca before glyf, retain the prefix and only the
 * glyphs referenced by this XML. All offsets are file-relative. */
static uint32_t table(const uint8_t *p, unsigned n, const char *name)
{
	if (n < 12 || sys_get_be16(p + 4) > (n - 12) / 16)
		return 0;
	for (unsigned i = 0; i < sys_get_be16(p + 4); i++) {
		const uint8_t *t = p + 12 + 16 * i;
		if (!memcmp(t, name, 4))
			return sys_get_be32(t + 8);
	}
	return 0;
}

/* The shipped streamable fonts place all layout tables before glyf.
 * Other TrueType fonts, such as DejaVu, may put loca after the outlines. */
bool stage_font_layout(const uint8_t *p, unsigned n)
{
	static const char *const required[] = { "head", "loca", "cmap", "hmtx", "hhea", "maxp" };
	uint32_t end = table(p, n, "glyf");
	if (end < 1024)
		return false;
	for (unsigned i = 0; i < ARRAY_SIZE(required); i++) {
		uint32_t offset = table(p, n, required[i]);
		if (!offset || offset >= end)
			return false;
	}
	return true;
}

static uint16_t glyph(const uint8_t *p, unsigned n, uint16_t cp)
{
	uint32_t off = table(p, n, "cmap");
	unsigned num;
	if (!off || off > n - 4)
		return 0;
	num = sys_get_be16(p + off + 2);
	if (num > (n - off - 4) / 8)
		return 0;
	for (unsigned k = 0; k < num; k++) {
		uint32_t a = sys_get_be32(p + off + 8 + k * 8);
		unsigned count;
		const uint8_t *sub;
		if (n - off < 16 || a > n - off - 16)
			continue;
		sub = p + off + a;
		if (sys_get_be16(sub) != 4)
			continue;
		count = sys_get_be16(sub + 6) / 2;
		if (count > (n - off - a - 16) / 8)
			continue;
		/* Format 4 orders segments by end code. A large CJK map can
		 * have thousands of segments. Look up even cold pairs in log n. */
		unsigned i = 0, hi = count;
		while (i < hi) {
			unsigned mid = i + (hi - i) / 2;
			if (cp > sys_get_be16(sub + 14 + 2 * mid))
				i = mid + 1;
			else
				hi = mid;
		}
		if (i < count) {
			unsigned start, delta, range, index;
			start = sys_get_be16(sub + 16 + 2 * (count + i));
			if (cp < start)
				return 0;
			delta = sys_get_be16(sub + 16 + 2 * (2 * count + i));
			index = 16 + 2 * (3 * count + i);
			range = sys_get_be16(sub + index);
			if (!range)
				return cp + delta;
			index += range + 2 * (cp - start);
			if (index <= n - off - a - 2) {
				unsigned id = sys_get_be16(sub + index);
				return id ? id + delta : 0;
			}
			return 0;
		}
	}
	return 0;
}

/* Either thread: reads only the immutable prefix. */
static bool glyph_range(const struct staged_entry *f, uint32_t cp, uint32_t *first, uint32_t *end)
{
	const uint8_t *p = f->data;
	uint32_t n = f->prefix, loca = table(p, n, "loca"), head = table(p, n, "head");
	unsigned stride, id;
	const uint8_t *q;

	if (cp > UINT16_MAX)
		return false;
	if (!head || head > n - 52 || !loca || loca > n - 8)
		return false;
	stride = sys_get_be16(p + head + 50) ? 4 : 2;
	id = glyph(p, n, cp);
	if (id + 2 > (n - loca) / stride)
		return false;
	q = p + loca + id * stride;
	*first = stride == 4 ? sys_get_be32(q) : 2 * sys_get_be16(q);
	*end = stride == 4 ? sys_get_be32(q + 4) : 2 * sys_get_be16(q + 2);
	if (*first > *end || *end > f->length - n)
		return false;
	*first += n;
	*end += n;
	return true;
}

static bool outlines(struct staged_file *f, const uint8_t *text)
{
	unsigned ascii = 0;
	for (;;) {
		uint32_t cp = 0, first, end;
		if (text) {
			while (*text && *text < 0x80)
				text++;
			if (!*text)
				break;
			cp = *text++;
			if (cp >= 0xc2 && cp < 0xe0 && text[0]) {
				cp = ((cp & 31) << 6) | (*text++ & 63);
			} else if (cp >= 0xe0 && cp < 0xf0 && text[0] && text[1]) {
				cp = ((cp & 15) << 12) | ((text[0] & 63) << 6) | (text[1] & 63);
				text += 2;
				/* U+FE0F asks for an emoji: see the next branch */
				if (cp == 0xfe0f)
					cp = 0x25a1;
			} else if (cp >= 0xf0 && cp <= 0xf4) {
				/*
				 * Beyond the BMP, likely an emoji, which the text normalizer turns
				 * into a private code point that views draw as U+25A1 until an
				 * emoji face exists: stage that outline instead
				 */
				cp = 0x25a1;
			} else
				continue;
		} else {
			/* TinyTTF probes ASCII for metrics even for CJK-only labels. */
			if (ascii == 128)
				break;
			cp = ascii++;
		}
		if (!glyph_range(f->entry, cp, &first, &end))
			return false;
		if (!retain(f, first, end))
			return false;
	}
	return true;
}

/* Worker only. Stage the outlines this request's text needs from a
 * streamed font, whether this request loaded its prefix or shares it.
 * A promoted font's request has no text and keeps no pins: its font
 * holds an entry lease and reads every outline on demand. */
static bool stage_text(struct request *s, struct staged_file *f)
{
	if (!f->entry->opened || s->direct_size)
		return true;
	if (!outlines(f, NULL))
		return false;
	/* Use decoded values so numeric XML escapes and literal UTF-8
	 * warm the same glyphs. Comments never allocate font data. */
	for (const struct ui_node *n = ui_first(s->doc); n; n = n->next)
		for (unsigned i = 0; i < n->count; i++) {
			const struct ui_field *field = &n->fields[i];

			if ((field->key == UI_CAPTION || field->key == UI_VALUE ||
			     field->key == UI_OPTIONS || field->key == UI_FORMAT ||
			     field->key == UI_PICKER_CAPTION || field->key == UI_EXTENSION) &&
			    !outlines(f, (const uint8_t *)field->text))
				return false;
		}
	return true;
}

/* Worker only. Whether the request already references the file of path */
static bool referenced(const struct request *s, const char *path)
{
	for (unsigned i = 0; i < s->count; i++)
		if (!strcmp(path, s->files[i]->entry->path))
			return true;
	return false;
}

/* Worker only. The request's own file, loaded first, stays private: it
 * carries the request's document, a promoted handle or the bytes
 * gui_preload_data() borrows. Every dependency is shared by path and
 * revision. */
static bool load(struct request *s, const char *path, bool optional)
{
	struct staged_entry *e = NULL;
	struct staged_file *f;
	const char *ext;
	uint8_t dir[1024];
	bool own = !s->count;

	if (strlen(path) >= PATH_BYTES || !resource_path(path))
		return false;
	if (referenced(s, path))
		return true;
	if (s->count >= MAX_FILES || atomic_load(&s->phase) != READING)
		return false;
	/* A file already staged at this revision is shared. Take a reference
	 * and never read its prefix again. */
	if (!own)
		e = entry_find(path, s->revision);
	if (e) {
		atomic_fetch_add(&e->refs, 1);
		f = ref_new(s, e);
		if (!f) {
			entry_put(e);
			return false;
		}
		return e->missing ? optional : stage_text(s, f);
	}
	e = entry_new(path, s->revision, !own);
	if (!e)
		return false;
	f = ref_new(s, e);
	if (!f) {
		entry_put(e);
		return false;
	}
	if (own && s->direct_size) {
		e->handle = s->original;
		e->opened = true;
		e->length = s->direct_size;
	} else if (!open_file(e)) {
		/* An absent file is a result other requests can share too. */
		e->loaded = e->missing;
		return optional && e->missing;
	}
	ext = strrchr(path, '.');
	e->prefix = e->length;
	if (ext && !strcmp(ext, ".ttf") && e->length > STAGE_FONT_THRESHOLD) {
		if (!read_at(e, s, 0, dir, sizeof(dir)))
			return false;
		/* A valid sfnt can put its layout tables after the outlines.
		 * Keep it whole only if it fits the same bounded stage. */
		if (stage_font_layout(dir, sizeof(dir)))
			e->prefix = table(dir, sizeof(dir), "glyf");
		if (e->prefix < sizeof(dir) || e->prefix > e->length)
			return false;
	}
	if (e->prefix >= LIMIT)
		return false;
	e->data = RESERVE(e->prefix + 1, &e->prefix_bytes, NULL);
	if (!e->data || !read_at(e, s, 0, e->data, e->prefix))
		return false;
	e->data[e->prefix] = 0;
	if (e->prefix == e->length) {
		fs_close(&e->handle);
		e->opened = false;
	}
	e->loaded = true;
	return stage_text(s, f);
}

/* Expat is reentrant. Use a private allocator so the parser never
 * enters LVGL, including on malformed documents and allocation failure. */
union allocation {
	struct {
		size_t size;
		/* A font catalog the worker keeps, no longer part of the budget */
		bool kept;
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
		struct request *slot;
#endif
	} hdr;
	max_align_t align;
};

static void *allocate(size_t size)
{
	union allocation *a;
	if (size > LIMIT)
		return NULL;
	a = RESERVE(sizeof(*a) + size,
		    active_parser ? &active_parser->parser_bytes : &unattributed_bytes, NULL);
	if (!a)
		return NULL;
	a->hdr.size = size;
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	a->hdr.slot = active_parser;
#endif
	return a + 1;
}
static void deallocate(void *ptr)
{
	if (ptr) {
		union allocation *a = (union allocation *)ptr - 1;

		RELEASE(a, sizeof(*a) + a->hdr.size,
			a->hdr.slot ? &a->hdr.slot->parser_bytes : &unattributed_bytes, NULL);
	}
}
static void *resize(void *ptr, size_t size)
{
	void *next = allocate(size);
	if (next && ptr) {
		union allocation *a = (union allocation *)ptr - 1;

		memcpy(next, ptr, MIN(size, a->hdr.size));
		deallocate(ptr);
	}
	return next;
}
/* Keep metadata and locale lookups on the same revision as the view.
 * Cache an absent optional pack too, so fallback never needs a filesystem
 * probe when the user chooses the preview. A page takes its packs whatever
 * it stages besides, for the catalog its fonts resolve with. */
static bool packs_load(struct request *s)
{
	const char *name = strrchr(s->path, '/');
	char path[PATH_BYTES];
	bool face = name && !strcmp(name, "/face.xml") && !strncmp(s->path, "faces/", 6);
	unsigned dir = face ? (unsigned)(name - s->path) + 1 : 0;

	if (face) {
		if (dir + sizeof("lang/1234567.txt") > sizeof(path))
			return false;
		memcpy(path, s->path, dir);
		strcpy(path + dir, "face.txt");
		if (!load(s, path, false))
			return false;
	}
	for (unsigned i = 0; i < 2; i++) {
		const char *lang = i ? "en" : s->language;
		if (!lang[0])
			continue;
		snprintf(path + dir, sizeof(path) - dir, "lang/%s.txt", lang);
		if ((face && !load(s, path, true)) || !load(s, path + dir, true))
			return false;
		if (!strcmp(lang, "en"))
			break;
	}
	return true;
}

/* Worker only. Warm the text of every pack the request staged into each of
 * its streamed fonts: labels bound to the pack's keys draw it. */
static bool packs_text(struct request *s)
{
	for (unsigned i = 1; i < s->count; i++) {
		struct staged_file *f = s->files[i];
		if (!f->entry->opened)
			continue;
		for (unsigned j = 1; j < s->count; j++) {
			const struct staged_entry *t = s->files[j]->entry;
			if (t->data && strstr(t->path, ".txt") && !outlines(f, t->data))
				return false;
		}
	}
	return true;
}

static bool cancelled(void *owner)
{
	struct request *s = owner;

	return atomic_load(&s->phase) != READING;
}

/* While the catalog is read its allocations go through the staging budget too, charged to
 * the request being resolved as the parser's are to the one being parsed. */
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
#define CATALOG_BYTES(slot) ((slot) ? &(slot)->catalog_bytes : &unattributed_bytes)
#else
#define CATALOG_BYTES(slot) NULL
#endif

static void *catalog_alloc(size_t size)
{
	union allocation *a;

	if (size > LIMIT)
		return NULL;
	a = RESERVE(sizeof(*a) + size, CATALOG_BYTES(active_catalog), NULL);
	if (!a)
		return NULL;
	a->hdr.size = size;
	a->hdr.kept = false;
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	a->hdr.slot = active_catalog;
#endif
	return a + 1;
}

static void catalog_free(void *ptr)
{
	union allocation *a = (union allocation *)ptr - 1;

	if (!ptr)
		return;
	if (a->hdr.kept) {
		osal_irq_state_t key = osal_irq_lock();

		stats.catalog_bytes -= sizeof(*a) + a->hdr.size;
		osal_irq_unlock(key);
		osal_free(a);
		return;
	}
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	RELEASE(a, sizeof(*a) + a->hdr.size, CATALOG_BYTES(a->hdr.slot), NULL);
#else
	RELEASE(a, sizeof(*a) + a->hdr.size, NULL, NULL);
#endif
}

/* Worker only. The font catalogs last read: one for the pages of the system and one for the
 * pages of the last face. A catalog is a few kilobytes and reading one opens every family's
 * description, so a page opened again must not read it again. Its inputs are resources, so
 * it holds for as long as the resource revision, the language and the face do. */
static struct {
	struct fonts_catalog *catalog;
	unsigned revision;
	char language[SIZEOF_FIELD(struct request, language)];
	char face[FONTS_NAME];
	/* Some of its families may be of /user, whose files are to be asked for one by one */
	bool user;
} catalogs[2];

/* Worker only. The catalog the fonts of s resolve with, kept from an earlier page or read now
 * with the packs staged for s and then kept in place of the last one of its kind; NULL when it
 * could not be read, with *error as font_catalog_read() leaves it. It is borrowed until the
 * next call. */
static const struct fonts_catalog *catalog_get(struct request *s, const char *face,
					       const struct fonts_pack *packs, unsigned pack_count,
					       struct font_catalog_error *error)
{
	static const struct fonts_memory memory = { catalog_alloc, catalog_free };
	unsigned kind = face ? 1 : 0;
	struct fonts_catalog *read = NULL;
	enum font_catalog_status status;
	union allocation *a;
	osal_irq_state_t key;
	size_t bytes;

	if (!face)
		face = "";
	if (catalogs[kind].catalog && catalogs[kind].revision == s->revision &&
	    !strcmp(catalogs[kind].language, s->language) && !strcmp(catalogs[kind].face, face))
		return catalogs[kind].catalog;
	fonts_catalog_destroy(catalogs[kind].catalog);
	catalogs[kind].catalog = NULL;
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	active_catalog = s;
#endif
	status = font_catalog_read(s->revision, kind ? face : NULL, packs, pack_count, &memory,
				   cancelled, s, &read, error);
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	active_catalog = NULL;
#endif
	if (status != FONT_CATALOG_READY)
		return NULL;
	/* It outlives the request from here, so the request and the budget give its bytes back:
	 * two of them are bounded by the catalog's own limits */
	a = (union allocation *)read - 1;
	bytes = sizeof(*a) + a->hdr.size;
	key = osal_irq_lock();
	a->hdr.kept = true;
	stats.used -= bytes;
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	s->catalog_bytes -= bytes;
#endif
	stats.catalog_bytes += bytes;
	stats.catalog_reads++;
	osal_irq_unlock(key);
	catalogs[kind].catalog = read;
	catalogs[kind].revision = s->revision;
	strcpy(catalogs[kind].language, s->language);
	strcpy(catalogs[kind].face, face);
	catalogs[kind].user = font_catalog_user(kind ? face : NULL);
	return read;
}

/* One list of a version 2 page while the worker resolves the page: the catalog's answer, what
 * names it, its kind, and the line of its declaration */
struct pending {
	struct fonts_result result;
	const char *name;
	enum stage_font_kind kind;
	uint32_t line;
};

/* The lists resolved so far, grown as the page names them and released once
 * they are copied into the block that stays with the request */
struct lists {
	struct pending *items;
	unsigned count, capacity;
	bool unmapped;
};

/* Worker only. Record that the fonts of s could not be resolved: the
 * catalog's reason and the line of the declaration that asked for the list,
 * 0 for a fault of the catalog itself. One line is logged per failure. */
static void font_failed(struct request *s, enum fonts_error error, uint32_t line, const char *file)
{
	s->font_error = error;
	s->font_line = line;
	if (file)
		LOG_WRN("%s: %s: %s", s->path, file, fonts_message(error));
	else
		LOG_WRN("%s line %u: %s", s->path, (unsigned)line, fonts_message(error));
}

/* Worker only. Resolve one list, of kind kind and going by name, and keep it. A failure fails
 * the request. */
static bool list_add(struct request *s, struct lists *l, const struct fonts_catalog *catalog,
		     const struct fonts_request *q, const char *name, enum stage_font_kind kind)
{
	struct fonts_diagnostic d;
	struct pending *p;
	enum fonts_error error;

	if (l->count == l->capacity) {
		unsigned capacity = l->capacity ? l->capacity * 2 : 4;
		struct pending *items =
			RESERVE(capacity * sizeof(*items), COUNTER(&s->font_list_bytes), NULL);

		if (!items)
			return false;
		if (l->count)
			memcpy(items, l->items, l->count * sizeof(*items));
		RELEASE(l->items, l->capacity * sizeof(*items), COUNTER(&s->font_list_bytes), NULL);
		l->items = items;
		l->capacity = capacity;
	}
	p = &l->items[l->count];
	error = fonts_resolve(catalog, q, &p->result, &d);
	if (error) {
		font_failed(s, error, q->line, NULL);
		return false;
	}
	if (p->result.unmapped && !l->unmapped) {
		/* The scripts without a family are the language's, the same for every list */
		for (unsigned i = 0; i < FONTS_SCRIPTS; i++)
			if (p->result.unmapped & (1u << i))
				LOG_WRN("%s: no font family covers %s", s->path,
					fonts_script_code(i));
		l->unmapped = true;
	}
	p->name = name;
	p->kind = kind;
	p->line = q->line;
	l->count++;
	return true;
}

/* Whether one of the text style lists kept so far already goes by name. A Font of the same id
 * is a list of another kind, and stands for no style: the page's <Font id="body"> does not
 * make body a text style the page names. */
static bool named(const struct lists *l, const char *name)
{
	for (unsigned i = 0; i < l->count; i++)
		if (l->items[i].kind == STAGE_FONT_LIST_STYLE && !strcmp(l->items[i].name, name))
			return true;
	return false;
}

/* The request's fully staged file of path, a pack or another text, or NULL
 * when it staged none */
static const struct staged_entry *staged_text(const struct request *s, const char *path)
{
	for (unsigned i = 1; i < s->count; i++) {
		const struct staged_entry *e = s->files[i]->entry;

		if (e->data && !strcmp(e->path, path))
			return e;
	}
	return NULL;
}

/*
 * Worker only. The fonts of a version 2 page, resolved once its document is parsed, with the
 * font catalog of the page's revision, the request's language and the system packs staged for
 * it: in document order, one list for each Font of the page, by id, and one for each distinct
 * text style the page names, by name, the root's own text style first where it names one; last,
 * the root's default ("body" where it names neither a text style nor a font and no text style
 * list is named body) as a text style list. A Font and a text style of one name are two lists, and
 * a page may resolve none, a root with one of the built-in fonts: it keeps no block. Every file
 * of every list is staged once as a shared dependency, from /user where the family is /user's.
 * The lists, with the catalog's paths copied, stay with the request until it is
 * discarded; the catalog is the worker's (catalog_get()). A failure of the
 * catalog, of a resolution or of a file fails the request with its reason and the line of the
 * declaration; a reservation that does not fit the budget marks the request as any other does.
 */
static bool resolve_fonts(struct request *s)
{
	/* The attributes that name a text style; a Font has the first alone */
	static const enum ui_key styled[] = { UI_TEXT_STYLE, UI_CAPTION_TEXT_STYLE,
					      UI_OPTION_TEXT_STYLE };
	struct font_catalog_error error = { 0 };
	struct lists lists = { 0 };
	struct fonts_request q = { .lang = s->language, .path = s->path };
	struct fonts_pack packs[2];
	const struct fonts_catalog *catalog;
	struct stage_font_list *out = NULL;
	struct stage_font_face *faces;
	const struct ui_node *n, *root = ui_first(s->doc);
	const char *face = NULL, *style, *at;
	char id[FONTS_NAME];
	char *paths;
	size_t lists_bytes = 0, faces_bytes = 0, paths_bytes = 0, bytes = 0;
	unsigned pack_count = 0;
	bool ok = false;

	/* A face's page resolves with the face's own families first */
	at = !strncmp(s->path, "faces/", 6) ? strchr(s->path + 6, '/') : NULL;
	if (at && !strcmp(at, "/face.xml") && (size_t)(at - s->path - 6) < sizeof(id)) {
		memcpy(id, s->path + 6, at - s->path - 6);
		id[at - s->path - 6] = '\0';
		face = id;
	}
	/* The system packs staged for the page, its language's first: each names the scripts
	 * its fonts are tried for */
	for (unsigned i = 0; i < 2 && pack_count < ARRAY_SIZE(packs); i++) {
		const char *lang = i ? "en" : s->language;
		const struct staged_entry *e;
		char path[24];

		if (!lang[0] || (i && !strcmp(lang, "en")))
			continue;
		snprintf(path, sizeof(path), "lang/%s.txt", lang);
		e = staged_text(s, path);
		if (e)
			packs[pack_count++] = (struct fonts_pack){
				.lang = lang,
				.text = { e->path, (const char *)e->data, e->length },
			};
	}
	catalog = catalog_get(s, face, packs, pack_count, &error);
	if (!catalog) {
		if (error.error != FONTS_OK)
			font_failed(s, error.error, 0, error.path[0] ? error.path : NULL);
		goto out;
	}
	/* Each Font by id and each text style once by name, in the order of the page */
	for (n = root; n; n = n->next) {
		const struct ui_field *size = ui_field(n, UI_SIZE),
				      *weight = ui_field(n, UI_WEIGHT);
		bool font = n->kind == UI_FONT;

		for (unsigned i = 0; i < (font ? 1 : ARRAY_SIZE(styled)); i++) {
			style = ui_text(n, styled[i]);
			if (!font && (!style || named(&lists, style)))
				continue;
			q.style = style;
			q.family = font ? ui_text(n, UI_FAMILY) : NULL;
			/* weight defaults to 400, tnum to false, and a size to the style's */
			q.weight = weight ? (uint16_t)weight->number : 400;
			q.size = size ? (uint16_t)size->number : 0;
			q.tnum = ui_field(n, UI_TNUM) && ui_field(n, UI_TNUM)->number;
			q.line = n->line;
			if (!list_add(s, &lists, catalog, &q, font ? ui_text(n, UI_ID) : style,
				      font ? STAGE_FONT_LIST_FONT : STAGE_FONT_LIST_STYLE))
				goto out;
		}
	}
	/* The root's default where it names neither a text style nor a font, and no text style list
	 * is body: a <Font id="body"> is a font, and does not make the page name the style */
	if (!ui_field(root, UI_TEXT_STYLE) && !ui_field(root, UI_TEXT_FONT) &&
	    !named(&lists, "body")) {
		q.style = "body";
		q.family = NULL;
		q.weight = 400;
		q.size = 0;
		q.tnum = false;
		q.line = root->line;
		if (!list_add(s, &lists, catalog, &q, "body", STAGE_FONT_LIST_STYLE))
			goto out;
	}
	/* Every file once, as a shared dependency; a family of /user is taken from /user whole */
	for (unsigned i = 0; i < lists.count; i++) {
		const struct fonts_result *r = &lists.items[i].result;

		for (unsigned k = 0; k < r->count; k++) {
			const char *path = r->faces[k].path;
			enum fonts_error reason;

			faces_bytes += sizeof(*faces);
			paths_bytes += strlen(path) + 1;
			/* Lists share most files; one is looked up and staged once */
			if (referenced(s, path + 2))
				continue;
			reason = catalogs[face ? 1 : 0].user ? font_catalog_member(path) : FONTS_OK;
			if (reason) {
				font_failed(s, reason, lists.items[i].line, NULL);
				goto out;
			}
			/* The request's files go by their path without the S: of the catalog's.
			 * A file that cannot be staged is missing to the page, as the catalog
			 * maps a file system error, whether it is absent or its /user file
			 * cannot be opened; a reservation the budget refused says so itself,
			 * and a cancelled request reports nothing */
			if (!load(s, path + 2, false)) {
				if (!s->over_budget && !cancelled(s))
					font_failed(s, FONTS_MISSING, lists.items[i].line, NULL);
				goto out;
			}
		}
	}
	/* The lists in one block that stays with the request: the catalog's paths die with
	 * the catalog, which the next page may replace, so they are copied. A page that resolves
	 * no list keeps no block: there is nothing to reserve, and a reservation of 0 bytes is a
	 * refusal */
	if (lists.count) {
		lists_bytes = lists.count * sizeof(*out);
		bytes = lists_bytes + faces_bytes + paths_bytes;
		out = RESERVE(bytes, COUNTER(&s->font_list_bytes), NULL);
		if (!out)
			goto out;
		faces = (struct stage_font_face *)((char *)out + lists_bytes);
		paths = (char *)out + lists_bytes + faces_bytes;
		for (unsigned i = 0; i < lists.count; i++) {
			const struct pending *p = &lists.items[i];

			out[i] = (struct stage_font_list){
				.kind = p->kind,
				.name = p->name,
				.faces = faces,
				.count = p->result.count,
				.line_height = p->result.line_height,
				.letter_spacing = p->result.letter_spacing,
			};
			for (unsigned k = 0; k < p->result.count; k++) {
				*faces++ =
					(struct stage_font_face){ paths, p->result.faces[k].size };
				strcpy(paths, p->result.faces[k].path);
				paths += strlen(paths) + 1;
			}
		}
	}
	s->fonts = out;
	s->font_bytes = bytes;
	s->font_count = lists.count;
	ok = true;
out:
	RELEASE(lists.items, lists.capacity * sizeof(*lists.items), COUNTER(&s->font_list_bytes),
		NULL);
	return ok;
}

/* The parser's allocator: Expat's, the document's and its expansion's */
static const struct ui_memory parser_memory = { allocate, resize, deallocate };

/* Worker only. The bytes of a Repeat's source, which repeat() staged for the request: path is
 * the S: path the Repeat names */
static bool source_bytes(void *owner, const char *path, const char **bytes, size_t *len)
{
	const struct staged_entry *e = staged_text(owner, path + 2);

	if (!e)
		return false;
	*bytes = (const char *)e->data;
	*len = e->length;
	return true;
}

/*
 * Worker only. Stage the source of each Repeat of the request's page as a dependency, shared by
 * path and revision as any other and released with the request, then expand the page with their
 * items (ui-format.md, "Repeated rows"), before anything reads the page's text or styles. The
 * copies are charged to the request's parser bytes, as the document is. A source that cannot be
 * staged fails the request at its Repeat's line; a source or a copy the reader rejects fails it
 * with the reader's diagnostic, and the document goes at once.
 */
static bool repeat(struct request *s)
{
	struct ui_diagnostic diagnostic;
	bool any = false;

	for (const struct ui_node *n = ui_first(s->doc); n; n = n->next) {
		if (n->kind != UI_REPEAT)
			continue;
		any = true;
		if (!load(s, ui_text(n, UI_SOURCE) + 2, false)) {
			s->diagnostic.line = n->line;
			return false;
		}
	}
	if (!any)
		return true;
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	active_parser = s;
#endif
	ui_expand(s->doc, &parser_memory, source_bytes, cancelled, s, &diagnostic);
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	active_parser = NULL;
#endif
	if (!diagnostic.error)
		return true;
	s->diagnostic = diagnostic;
	if (diagnostic.error != UI_CANCELLED)
		LOG_WRN("%s line %u %s", s->path, diagnostic.line, ui_message(diagnostic.error));
	ui_destroy(s->doc);
	s->doc = NULL;
	return false;
}

static bool add_folder(void *owner, const char *name)
{
	struct request *s = owner;
	struct gui_folder *f;
	size_t n = strlen(name) + 1;

	if (cancelled(s))
		return false;
	f = RESERVE(sizeof(*f) + n, &s->folder_bytes, NULL);
	if (!f)
		return false;
	memcpy(f->name, name, n);
	f->next = s->folders;
	s->folders = f;
	return true;
}

static bool prepare(struct request *s)
{
	const char *ext = strrchr(s->path, '.');
	const struct staged_entry *e;
	uint32_t start;
	bool ok;

	if (s->directory)
		return sys_folders(s->path, add_folder, s);
	if (!load(s, s->path, false))
		return false;
	if (!ext || strcmp(ext, ".xml"))
		return true;
	e = s->files[0]->entry;
	start = ui_trace_begin();
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	active_parser = s;
#endif
	s->doc = ui_parse(e->data, e->length, &parser_memory, cancelled, s, &s->diagnostic);
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	active_parser = NULL;
#endif
	ui_trace_end(UI_XML, start, s->doc != NULL);
	if (s->doc) {
		/* A page names its fonts by text style or family, which the worker resolves
		 * with the font catalog once the document is parsed and its Repeats expanded
		 * (text-fonts.md, "Resolution"); its packs are staged for that */
		for (const struct ui_node *n = ui_first(s->doc); n; n = n->next)
			if (n->kind == UI_IMAGE_SOURCE && !load(s, ui_text(n, UI_SRC), false))
				return false;
		if (!repeat(s) || !packs_load(s))
			return false;
		start = ui_trace_begin();
		ok = resolve_fonts(s);
		ui_trace_end(UI_RESOLVE, start, ok);
		return ok && packs_text(s);
	}
	if (s->diagnostic.error != UI_CANCELLED)
		LOG_WRN("%s line %u %s", s->path, s->diagnostic.line,
			ui_message(s->diagnostic.error));
	return false;
}

static void worker(void *arg)
{
	struct request *s = arg;
	int expected = READING;
	uint32_t start;

	if (atomic_load(&s->phase) == READING) {
		preparing_thread = k_current_get();
		preparing = s;
#ifdef CONFIG_JANUS_GUI_PROFILE
		ui_trace_end(UI_PREPARE_WAIT, s->asked, 1);
#endif
		start = ui_trace_begin();
		s->failed = !prepare(s);
		ui_trace_end(UI_PREPARE, start, !s->failed);
		preparing = NULL;
		/* What did not fit may be tried again, and its owner says so if not */
		if (atomic_load(&s->phase) == READING && s->failed && !s->over_budget &&
		    !s->diagnostic.error && !s->font_error)
			LOG_WRN("cannot stage %s after %u file(s), %u bytes in use", s->path,
				(unsigned)s->count, (unsigned)stats.used);
		/* What does not fit leaves the room to those after it. A handle that is to be
		 * given back stays */
		if (s->failed && s->over_budget && !s->direct_size)
			unstage(s);
		if (atomic_compare_exchange_strong(&s->phase, &expected, READY)) {
			gui_wake();
			return;
		}
	}
	discard(s);
	gui_wake();
}

/* GUI thread. Make room for one more outline in an entry's fixed set. */
static bool grow_fixed(struct staged_entry *e)
{
	unsigned capacity;
	struct outline **items;

	if (e->used < e->capacity)
		return true;
	capacity = e->capacity ? e->capacity * 2 : 32;
	items = RESERVE(capacity * sizeof(*items), &e->fixed_array_bytes, NULL);
	if (!items)
		return false;
	if (e->used)
		memcpy(items, e->fixed, e->used * sizeof(*items));
	RELEASE(e->fixed, e->capacity * sizeof(*items), &e->fixed_array_bytes, NULL);
	e->fixed = items;
	e->capacity = capacity;
	return true;
}

/* GUI thread: how often a request has made room for others, as its outlines were merged into those
 * that are there already, or as it went. */
static unsigned room;

/*
 * GUI thread. The first time the GUI observes a request READY, before any
 * lease can read through it, merge its private outlines into the shared
 * fixed sets. A range the set already holds gains a pin and the copy is
 * freed. Afterwards mine lists the shared outlines this request pins.
 * When the set cannot grow, the outline is freed and its glyph is read on
 * demand like any other dynamic glyph.
 */
static void publish(struct request *s)
{
	if (s->published || s->failed || atomic_load(&s->phase) != READY)
		return;
	s->published = true;
	room++;
	for (unsigned k = 0; k < s->count; k++) {
		struct staged_file *f = s->files[k];
		struct staged_entry *e = f->entry;
		unsigned kept = 0;

		for (unsigned i = 0; i < f->count; i++) {
			struct outline *o = f->mine[i];
			unsigned at = after(e->fixed, e->used, o->offset);
			struct outline *have = at ? e->fixed[at - 1] : NULL;

			if (have && have->offset == o->offset) {
				have->pins++;
				RELEASE(o, sizeof(*o) + o->size, &s->private_outline_bytes,
					&s->private_count);
				f->mine[kept++] = have;
			} else if (grow_fixed(e)) {
				MOVE(sizeof(*o) + o->size, &s->private_outline_bytes,
				     &s->private_count, &e->fixed_outline_bytes, &e->fixed_count);
				o->pins = 1;
				memmove(e->fixed + at + 1, e->fixed + at,
					(e->used - at) * sizeof(*e->fixed));
				e->fixed[at] = o;
				e->used++;
				f->mine[kept++] = o;
			} else {
				RELEASE(o, sizeof(*o) + o->size, &s->private_outline_bytes,
					&s->private_count);
			}
		}
		f->count = kept;
	}
}

/* GUI thread. Drop a published request's pins before the worker reclaims
 * it. An outline nobody pins leaves the fixed set and is freed here,
 * never while stage_read() copies from it. The epoch change makes cached
 * glyph lookups probe again. */
static void unpin(struct request *s)
{
	if (!s->published)
		return;
	s->published = false;
	for (unsigned k = 0; k < s->count; k++) {
		struct staged_file *f = s->files[k];
		struct staged_entry *e = f->entry;

		for (unsigned i = 0; i < f->count; i++) {
			struct outline *o = f->mine[i];
			unsigned at;

			if (--o->pins)
				continue;
			at = after(e->fixed, e->used, o->offset) - 1;
			memmove(e->fixed + at, e->fixed + at + 1,
				(e->used - at - 1) * sizeof(*e->fixed));
			e->used--;
			RELEASE(o, sizeof(*o) + o->size, &e->fixed_outline_bytes, &e->fixed_count);
			e->epoch++;
		}
		RELEASE(f->mine, f->capacity * sizeof(*f->mine), &s->pin_array_bytes, NULL);
		f->mine = NULL;
		f->count = f->capacity = 0;
		if (!e->used) {
			RELEASE(e->fixed, e->capacity * sizeof(*e->fixed), &e->fixed_array_bytes,
				NULL);
			e->fixed = NULL;
			e->capacity = 0;
		}
	}
}

/* GUI thread. A request lease holds its request, and with it the
 * request's pins, and a reference to the entry until stage_close(). */
static void lease(struct staged_file *f)
{
	f->slot->readers++;
	atomic_fetch_add(&f->entry->refs, 1);
}

/* GUI thread. An entry lease holds the entry only. The caller holds a
 * reference already, so the entry cannot go meanwhile. */
static struct staged_file *hold(struct staged_entry *e)
{
	e->leases++;
	atomic_fetch_add(&e->refs, 1);
	return &e->self;
}

static void reap(struct request *s)
{
	if (s->owner || s->readers)
		return;
	unpin(s);
	/* One that did not fit has given all back already */
	room += s->count != 0;
	atomic_store(&s->phase, REAP);
	osal_work_submit(s->job);
}

stage_reclaim_fn stage_set_reclaim(stage_reclaim_fn fn)
{
	stage_reclaim_fn previous = releaser;

	releaser = fn;
	return previous;
}

/*
 * GUI thread. A request that failed only because staging was full is tried
 * again for as long as others make room. Each of them brings its own copy
 * of the outlines it needs, most of them the same ones, until the GUI has
 * seen it: a change of the language stages all pages at once, and some
 * copies are more than the budget has. So those that wait to be seen are
 * merged first. If nobody has made room since this one was submitted, the
 * reclaim callback may release something once, such as idle font faces.
 * All that is freed by the worker, which runs that work before it clears
 * this slot, so the retry sees the room. The owner keeps its slot and sees
 * GUI_LOADING meanwhile. A failed request has no readers and was never
 * published.
 */
static bool again(struct request *s)
{
	if (!s->over_budget)
		return false;
	for (unsigned i = 0; i < SLOT_COUNT; i++)
		publish(&slots[i]);
	if (s->room == room) {
		if (s->trimmed || !releaser || !releaser())
			return false;
		s->trimmed = true;
	}
	stats.retries++;
	atomic_store(&s->resubmit, true);
	atomic_store(&s->phase, REAP);
	osal_work_submit(s->job);
	return true;
}

/* GUI thread. A free slot, or one cleared for a resubmission whose owner
 * has gone in the meantime. */
static bool vacant(struct request *s)
{
	if (atomic_load(&s->phase) == AGAIN && !s->owner)
		atomic_store(&s->phase, FREE);
	return atomic_load(&s->phase) == FREE;
}

void gui_preload_release(const void *owner)
{
	if (!owner)
		return;
	for (unsigned i = 0; i < SLOT_COUNT; i++) {
		struct request *s = &slots[i];
		int expected = READING;
		if (s->owner != owner)
			continue;
		s->owner = NULL;
		if (atomic_compare_exchange_strong(&s->phase, &expected, CANCELLED))
			stats.cancelled++;
		else if (expected == READY)
			reap(s);
		else if (expected == AGAIN)
			atomic_store(&s->phase, FREE);
	}
}

/* Publish only after all fields and the optional live handle are set. */
static int submit(struct request *free_slot, const void *owner, const char *path, unsigned rev,
		  const char *lang, struct fs_file_t *handle, off_t size, bool directory)
{
	if (free_slot) {
		free_slot->direct_size = size;
		if (handle)
			free_slot->original = *handle;
	}
	if (!free_slot)
		return GUI_LOAD_FAILED;
	if (!queue)
		queue = osal_workq_create("gui_io", 12288, 22);
	if (!queue)
		return GUI_LOAD_FAILED;
	/* No entry may exist before the worker can take its final put. */
	if (!reclaim)
		reclaim = osal_work_create(queue, reclaim_entries, NULL);
	if (!reclaim)
		return GUI_LOAD_FAILED;
	if (!free_slot->job)
		free_slot->job = osal_work_create(queue, worker, free_slot);
	if (!free_slot->job)
		return GUI_LOAD_FAILED;
	free_slot->owner = owner;
	free_slot->revision = rev;
	free_slot->failed = false;
	free_slot->over_budget = false;
	free_slot->trimmed = false;
	free_slot->room = room;
	free_slot->told = false;
	free_slot->published = false;
	free_slot->directory = directory;
	snprintf(free_slot->language, sizeof(free_slot->language), "%s", lang);
	strcpy(free_slot->path, path);
#ifdef CONFIG_JANUS_GUI_PROFILE
	free_slot->asked = ui_trace_begin();
#endif
	atomic_store(&free_slot->phase, READING);
	if (osal_work_submit(free_slot->job) != OSAL_OK) {
		free_slot->owner = NULL;
		atomic_store(&free_slot->phase, FREE);
		return GUI_LOAD_FAILED;
	}
	stats.queued++;
	return GUI_LOADING;
}

static bool retry_pending;
static uint32_t retry_start;

int stage_retry(void)
{
	if (!retry_pending) {
		retry_pending = true;
		retry_start = osal_time_ms();
	}
	return GUI_LOADING;
}

uint32_t stage_delay(uint32_t idle)
{
	uint32_t elapsed;
	if (!retry_pending)
		return idle;
	elapsed = osal_time_ms() - retry_start;
	return MIN(idle, elapsed >= 120 ? 1 : 120 - elapsed);
}

/* Take exclusive ownership of the existing Zephyr file. A revision
 * change must never redirect an old TinyTTF instance to a new file, so
 * the promoted font gets a private entry no other request can share.
 * The font keeps an entry lease only: the request that staged its prefix
 * is released here and its slot is reclaimed. On allocation or read
 * failure return ownership for a timed retry. */
int stage_promote(const void *owner, const char *path, struct fs_file_t *handle, off_t size,
		  struct staged_file **out)
{
	struct request *available = NULL;
	for (unsigned i = 0; i < SLOT_COUNT; i++) {
		struct request *s = &slots[i];
		if (s->owner != owner) {
			if (!available && vacant(s))
				available = s;
			continue;
		}
		if (atomic_load(&s->phase) != READY)
			return GUI_LOADING;
		if (s->failed) {
			*handle = s->original;
			if (s->count)
				s->files[0]->entry->opened = false;
			s->direct_size = 0;
			gui_preload_release(owner);
			return GUI_LOAD_FAILED;
		}
		*out = hold(s->files[0]->entry);
		gui_preload_release(owner);
		return GUI_READY;
	}
	if (submit(available, owner, path, 0, "", handle, size, false) < 0)
		return GUI_LOAD_FAILED;
	fs_file_t_init(handle);
	return GUI_LOADING;
}

/* GUI thread. The language a request is staged for and a new plan's
 * document must match: English until one is set. */
static const char *current_language(void)
{
	const char *lang = text_language();

	return lang ? lang : "en";
}

static enum gui_load request(const void *owner, const char *path, const struct gui_folder **out)
{
	unsigned rev = resource_revision();
	const char *lang = current_language();
	struct request *free_slot = NULL;

	if (!owner || !path || strncmp(path, "S:", 2))
		return GUI_LOAD_FAILED;
	path += 2;
	while (*path == '/')
		path++;
	if (!resource_path(path) || strlen(path) >= PATH_BYTES)
		return GUI_LOAD_FAILED;
	for (unsigned i = 0; i < SLOT_COUNT; i++) {
		struct request *s = &slots[i];
		if (s->owner == owner) {
			if (s->directory != (out != NULL) || s->revision != rev ||
			    strcmp(s->language, lang) || strcmp(s->path, path)) {
				gui_preload_release(owner);
			} else if (atomic_load(&s->phase) == AGAIN) {
				bool trimmed = s->trimmed;

				if (submit(s, owner, path, rev, lang, NULL, 0, out != NULL) < 0)
					return GUI_LOAD_FAILED;
				s->trimmed = trimmed;
				return GUI_LOADING;
			} else if (atomic_load(&s->phase) != READY) {
				return GUI_LOADING;
			} else if (s->failed) {
				if (again(s))
					return GUI_LOADING;
				if (s->over_budget && !s->told)
					LOG_WRN("cannot stage %s: %u bytes in use", s->path,
						(unsigned)stats.used);
				s->told = true;
				stats.failures++;
				return GUI_LOAD_FAILED;
			} else {
				publish(s);
				if (out)
					*out = s->folders;
				return GUI_READY;
			}
		}
		if (!free_slot && vacant(s))
			free_slot = s;
	}
	return submit(free_slot, owner, path, rev, lang, NULL, 0, out != NULL);
}

enum gui_load gui_preload(const void *owner, const char *path)
{
	return request(owner, path, NULL);
}

enum gui_load gui_preload_folders(const void *owner, const char *path,
				  const struct gui_folder **out)
{
	if (!out)
		return GUI_LOAD_FAILED;
	*out = NULL;
	return request(owner, path, out);
}

const char *gui_preload_data(const void *owner, size_t *size)
{
	if (size)
		*size = 0;
	for (unsigned i = 0; owner && i < SLOT_COUNT; i++) {
		const struct request *s = &slots[i];
		const struct staged_entry *e;

		if (s->owner != owner || atomic_load(&s->phase) != READY || s->failed ||
		    s->directory || !s->count)
			continue;
		e = s->files[0]->entry;
		if (e->missing || e->prefix != e->length)
			return NULL;
		if (size)
			*size = e->length;
		return (const char *)e->data;
	}
	return NULL;
}

const struct staged_entry *stage_entry(const struct staged_file *file)
{
	return file ? file->entry : NULL;
}

/* GUI thread. The ready request's reference to a file, published, or
 * NULL. A missing optional file sets *length to -ENOENT. */
static struct staged_file *find(const char *path, unsigned revision, off_t *length)
{
	for (unsigned i = 0; i < SLOT_COUNT; i++) {
		struct request *s = &slots[i];
		if (atomic_load(&s->phase) != READY || s->failed || (!s->owner && !s->doc) ||
		    s->direct_size || s->revision != revision)
			continue;
		for (unsigned k = 0; k < s->count; k++) {
			struct staged_file *f = s->files[k];
			if (!strcmp(path, f->entry->path)) {
				stats.hits++;
				if (f->entry->missing) {
					*length = -ENOENT;
					return NULL;
				}
				publish(s);
				*length = f->entry->length;
				return f;
			}
		}
	}
	return NULL;
}

struct staged_file *stage_open(const char *path, unsigned revision, off_t *length)
{
	struct staged_file *f = find(path, revision, length);

	if (f)
		lease(f);
	return f;
}

struct staged_file *stage_open_entry(const char *path, unsigned revision, off_t *length)
{
	struct staged_file *f = find(path, revision, length);

	return f ? hold(f->entry) : NULL;
}

const char *gui_preload_error(const void *owner, uint32_t *line)
{
	if (line)
		*line = 0;
	for (size_t i = 0; owner && i < SLOT_COUNT; i++) {
		const struct request *s = &slots[i];

		if (s->owner != owner || atomic_load(&s->phase) != READY || !s->failed)
			continue;
		if (line)
			*line = s->diagnostic.line;
		if (s->over_budget)
			return "staging budget exceeded";
		if (s->font_error) {
			if (line)
				*line = s->font_line;
			return fonts_message(s->font_error);
		}
		return s->diagnostic.error ? ui_message(s->diagnostic.error) :
					     "resource unavailable";
	}
	return NULL;
}

/*
 * GUI thread. A request lease on the main document of a ready request for
 * path at revision in the current language, or NULL. Requests in another
 * language, failed ones and those without a document are skipped before
 * they are published, counted or leased, and the search goes on. A
 * request whose owner has gone qualifies while a lease still holds it.
 * Only the slot table is read: no file is opened and nothing is queued.
 */
static struct staged_file *open_document(const char *path, unsigned revision)
{
	const char *lang = current_language();

	for (unsigned i = 0; i < SLOT_COUNT; i++) {
		struct request *s = &slots[i];

		if (atomic_load(&s->phase) != READY || s->failed || !s->doc || !s->count ||
		    s->revision != revision || strcmp(s->language, lang) || strcmp(s->path, path))
			continue;
		stats.hits++;
		publish(s);
		lease(s->files[0]);
		return s->files[0];
	}
	return NULL;
}

const struct ui_document *stage_document(const char *path, unsigned revision,
					 struct staged_file **lease)
{
	*lease = open_document(path, revision);
	return *lease ? (*lease)->slot->doc : NULL;
}

const struct stage_font_list *stage_fonts(const struct staged_file *lease, unsigned *count)
{
	const struct request *s = lease->slot;

	*count = s ? s->font_count : 0;
	return s ? s->fonts : NULL;
}

void stage_close(struct staged_file *f)
{
	if (!f->slot) {
		f->entry->leases--;
		entry_drop(f->entry);
		return;
	}
	/* The request still holds its own entry reference: never the last. */
	atomic_fetch_sub(&f->entry->refs, 1);
	f->slot->readers--;
	reap(f->slot);
}

/* One worker owns the file position. The GUI owns the cache and only
 * publishes a transfer after pinning its slot. Neither side waits for
 * the other. Do not replace an outline while LVGL may still be drawing. */
#define GLYPH_WINDOW 16
/* Retain the active working set across a burst of reflow passes. Do
 * not chase the tail if a paragraph is bigger than the cache. */
#define GLYPH_TARGET 256
#define GLYPH_LIMIT  512
#define BURST_GAP    250

enum transfer_state {
	TRANSFER_EMPTY,
	TRANSFER_WANT,
	TRANSFER_DONE
};
/* A transfer holds a reference to the entry it reads, not a request,
 * until stage_collect(). */
struct transfer {
	atomic_int state;
	struct staged_entry *entry;
	uint32_t start, length;
	struct outline *result;
};

static struct transfer transfers[GLYPH_WINDOW];
static osal_work_t fetch;
static unsigned inflight;

/* Worker. The outline is linked into the entry's recent list only by
 * stage_collect() on the GUI thread. */
static void read_outlines(void *unused)
{
	(void)unused;
	for (unsigned i = 0; i < GLYPH_WINDOW; i++) {
		struct transfer *t = &transfers[i];
		struct staged_entry *e;
		struct outline *o;

		if (atomic_load(&t->state) != TRANSFER_WANT)
			continue;
		e = t->entry;
		o = RESERVE(sizeof(*o) + t->length, &e->recent_outline_bytes, &e->recent_count);
		if (o) {
			o->offset = t->start;
			o->size = t->length;
			if (!read_at(e, NULL, t->start, o->bytes, t->length)) {
				RELEASE(o, sizeof(*o) + o->size, &e->recent_outline_bytes,
					&e->recent_count);
				o = NULL;
			}
		}
		t->result = o;
		atomic_store(&t->state, TRANSFER_DONE);
		gui_wake();
	}
}

uint32_t stage_epoch(const struct staged_file *f)
{
	return f->entry->epoch;
}

int stage_glyph(struct staged_file *f, uint32_t cp)
{
	struct transfer *room = NULL;
	struct staged_entry *e;
	uint32_t start, end;

	/* Everything else, ASCII too, may be unpinned behind an entry lease. */
	if (!f || !f->entry->opened || cp < 0x20 || cp > UINT16_MAX)
		return GUI_READY;
	e = f->entry;
	if (!glyph_range(e, cp, &start, &end))
		return GUI_LOAD_FAILED;
	if (start == end || fixed_at(e, start))
		return GUI_READY;
	for (struct outline **link = &e->recent; *link; link = &(*link)->next) {
		struct outline *o = *link;

		if (o->offset != start)
			continue;
		if (o->seen != e->burst) {
			e->protected_count++;
			o->seen = e->burst;
		}
		*link = o->next;
		o->next = e->recent;
		e->recent = o;
		return GUI_READY;
	}
	for (unsigned i = 0; i < GLYPH_WINDOW; i++) {
		struct transfer *t = &transfers[i];

		if (atomic_load(&t->state) == TRANSFER_EMPTY)
			room = t;
		else if (t->entry == e && t->start == start)
			return GUI_LOADING;
	}
	uint32_t now = osal_time_ms();
	if (!e->queued && (!e->burst || now - e->last_miss >= BURST_GAP)) {
		e->burst++;
		e->protected_count = 0;
	}
	if (e->failed && now - e->failed_at < 100)
		return stage_retry();
	if (e->protected_count + e->queued >= GLYPH_LIMIT)
		return GUI_LOAD_FAILED;
	e->last_miss = now;
	if (!room)
		return GUI_LOADING;
	if (!fetch)
		fetch = osal_work_create(queue, read_outlines, NULL);
	if (!fetch)
		return stage_retry();
	room->start = start;
	room->length = end - start;
	room->entry = e;
	atomic_fetch_add(&e->refs, 1);
	inflight++;
	e->queued++;
	atomic_store(&room->state, TRANSFER_WANT);
	osal_work_submit(fetch);
	return GUI_LOADING;
}

bool stage_collect(void)
{
	bool changed = false;

	if (retry_pending && osal_time_ms() - retry_start >= 120) {
		retry_pending = false;
		changed = true;
	}
	if (!inflight)
		return changed;
	for (unsigned i = 0; i < GLYPH_WINDOW; i++) {
		struct transfer *t = &transfers[i];
		struct staged_entry *e;
		struct outline *o;

		if (atomic_load(&t->state) != TRANSFER_DONE)
			continue;
		e = t->entry;
		o = t->result;
		e->queued--;
		if (o) {
			o->seen = e->burst;
			e->protected_count++;
			o->next = e->recent;
			e->recent = o;
			stats.glyph_reads++;
			if (++e->nrecent > GLYPH_TARGET && e->nrecent > e->protected_count) {
				struct outline **last = &e->recent;
				for (struct outline **p = last; *p; p = &(*p)->next)
					if ((*p)->seen != e->burst)
						last = p;
				struct outline *next = (*last)->next;
				RELEASE(*last, sizeof(**last) + (*last)->size,
					&e->recent_outline_bytes, &e->recent_count);
				*last = next;
				e->nrecent--;
				e->epoch++;
				stats.glyph_evictions++;
			}
		} else {
			e->failed = true;
			e->failed_at = osal_time_ms();
			stats.glyph_errors++;
		}
		atomic_store(&t->state, TRANSFER_EMPTY);
		inflight--;
		entry_drop(e);
		changed = true;
	}
	return changed;
}

/*
 * The worker moves a slot out of READING, CANCELLED and REAP, decrements reclaiming and turns a
 * TRANSFER_WANT into TRANSFER_DONE. READY, AGAIN and TRANSFER_DONE wait for the GUI thread, so
 * they do not count here.
 */
bool gui_preload_settled(void)
{
	osal_irq_state_t key = osal_irq_lock();
	bool settled = !reclaiming;

	for (unsigned i = 0; settled && i < SLOT_COUNT; i++) {
		int phase = atomic_load(&slots[i].phase);

		settled = phase != READING && phase != CANCELLED && phase != REAP;
	}
	for (unsigned i = 0; settled && i < GLYPH_WINDOW; i++)
		settled = atomic_load(&transfers[i].state) != TRANSFER_WANT;
	osal_irq_unlock(key);
	return settled;
}

/* GUI thread. Copies bytes out, so the GUI thread may free an outline
 * between reads but never during one. */
ssize_t stage_read(struct staged_file *file, off_t pos, void *buf, uint32_t len)
{
	const struct staged_entry *f = file->entry;
	unsigned done = 0;

	if (pos < 0 || pos > (off_t)f->length)
		return -EINVAL;
	len = MIN(len, f->length - (uint32_t)pos);
	while (done < len) {
		uint32_t offset = pos + done, n;
		const uint8_t *src;
		if (offset < f->prefix) {
			n = MIN(f->prefix - offset, len - done);
			src = f->data + offset;
		} else {
			const struct outline *o = fixed_at(f, offset);

			if (!o) {
				o = f->recent;
				while (o && offset - o->offset >= o->size)
					o = o->next;
			}
			if (!o) {
				stats.fallback++;
				return -EAGAIN;
			}
			n = MIN(o->size - (offset - o->offset), len - done);
			src = o->bytes + (offset - o->offset);
		}
		memcpy((uint8_t *)buf + done, src, n);
		done += n;
	}
	return done;
}

#ifdef CONFIG_JANUS_PRELOAD_LEDGER
bool stage_glyph_range(const struct staged_file *file, uint32_t cp, uint32_t *start, uint32_t *end)
{
	return file && file->entry->opened && glyph_range(file->entry, cp, start, end);
}
#endif
