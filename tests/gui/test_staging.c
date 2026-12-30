// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Shared staging with a firmware-like 640 KiB budget: one staged copy per
 * file and revision, the union of outlines pinned by live requests, and
 * leases that outlive their requests. The ledger accounts every byte.
 */
#include "harness.h"

#ifdef CONFIG_JANUS_PRELOAD_LEDGER

#include "gui/gui.h"
#include "gui/preload.h"
#include "resources/path.h"
#include "text/text.h"
#include "zephyr/preload.h"

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define PAGE_A		    "S:test/xml/staging_about.xml"
#define PAGE_B		    "S:test/xml/staging_datetime.xml"
#define PAGE_C		    "S:test/xml/staging_mixed.xml"
#define NOTO_PATH	    "fonts/noto-sans-sc/NotoSansSC-w500-gb2312.ttf"
#define NOTO_400_PATH	    "fonts/noto-sans-sc/NotoSansSC-w400-gb2312.ttf"
#define INSTRUMENT_PATH	    "fonts/instrument-sans/InstrumentSans-w400.ttf"
#define INSTRUMENT_550_PATH "fonts/instrument-sans/InstrumentSans-w550.ttf"
#define NOTO_PREFIX_BYTES   (91668u + 1u)
/* InstrumentSans-w550.ttf is 37,072 bytes (< STAGE_FONT_THRESHOLD), staged whole + NUL. */
#define INSTRUMENT_550_BYTES (37072u + 1u)
#define V2_PAGE		     "S:test/xml/v2_default.xml"
#define FACE_PAGE	     "S:faces/fontface/face.xml"
/* A page whose Repeat's source is a dependency of its own, two the reader fails, whose source
 * has an item too many and whose Repeat's child a field the source does not name, and one whose
 * source the system does not have */
#define REPEAT_PAGE	   "S:test/xml/repeat.xml"
#define REPEAT_MANY	   "S:test/xml/repeat_many.xml"
#define REPEAT_UNKNOWN	   "S:test/xml/repeat_unknown.xml"
#define REPEAT_MISSING	   "S:test/xml/repeat_missing.xml"
#define REPEAT_SOURCE	   "apps/tapp/repeat/languages.txt"
#define REPEAT_MANY_SOURCE "apps/tapp/repeat/many.txt"
#define REPEAT_NO_SOURCE   "apps/tapp/repeat/missing.txt"
/* stats.used for pages A and B in A0, when each request staged its own copy of Noto w500. */
#define A0_TWO_PAGES_USED 233826u
#define OUTLINE_MAX	  1024u

/* Han code points of the fixtures' labels: used only by page A, only by
 * page B, and by both. */
static const uint32_t only_a[] = { 0x5173, 0x4e8e, 0x672c, 0x8bbe };
static const uint32_t only_b[] = { 0x949f, 0x661f, 0x671f, 0x65e5 };
static const uint32_t both[] = { 0x673a, 0x95f4 };

struct ledger_totals {
	size_t files;
	size_t prefix;
	size_t fixed_array;
	size_t fixed_outline;
	size_t recent_outline;
	size_t refs;
	size_t parser;
	size_t folders;
	size_t private_outline;
	size_t pins;
	size_t catalog;
	size_t font_lists;
	size_t grand;
};

static struct gui_preload_ledger_entry s_requests[GUI_PRELOAD_LEDGER_MAX_SLOTS];
static struct gui_preload_ledger_file s_files[GUI_PRELOAD_LEDGER_MAX_ENTRIES];
static struct gui_preload_ledger_summary s_sum;
static int s_count;
/* Fixed outlines of Noto Sans SC with A and B both live, from the first order. */
static unsigned s_union_count;

static const char *phase_name(enum gui_preload_phase phase)
{
	switch (phase) {
	case GUI_PRELOAD_READING:
		return "READING";
	case GUI_PRELOAD_CANCELLED:
		return "CANCELLED";
	case GUI_PRELOAD_READY:
		return "READY";
	case GUI_PRELOAD_REAP:
		return "REAP";
	default:
		return "FREE";
	}
}

static void query(void)
{
	s_count = gui_preload_ledger(s_requests, ARRAY_SIZE(s_requests), s_files,
				     ARRAY_SIZE(s_files), &s_sum);
}

/* Print the ledger and check that every byte is accounted exactly once. */
static struct ledger_totals snapshot(const char *label)
{
	struct ledger_totals tot = { 0 };
	struct gui_preload_stats st;

	query();
	gui_preload_stats(&st);
	printf("\n=== staging ledger: %s ===\n", label);
	printf("stats: used=%zu peak=%zu budget=%u live=%u pending=%u files=%u unattributed=%zu\n",
	       s_sum.stats.used, s_sum.stats.peak, CONFIG_JANUS_PRELOAD_KB * 1024u,
	       s_sum.stats.live, s_sum.stats.pending, s_sum.total_files, s_sum.unattributed_bytes);
	for (unsigned i = 0; i < s_sum.file_count; i++) {
		const struct gui_preload_ledger_file *f = &s_files[i];

		tot.files += f->struct_bytes;
		tot.prefix += f->prefix_bytes;
		tot.fixed_array += f->fixed_array_bytes;
		tot.fixed_outline += f->fixed_outline_bytes;
		tot.recent_outline += f->recent_outline_bytes;
		printf("  [%u] %-36s rev=%u refs=%u len=%7u struct=%zu prefix=%7zu "
		       "fixed=%3u(%zu+%zu) recent=%u(%zu)%s%s\n",
		       i, f->path, f->revision, f->refs, (unsigned int)f->length, f->struct_bytes,
		       f->prefix_bytes, f->fixed_count, f->fixed_array_bytes,
		       f->fixed_outline_bytes, f->recent_count, f->recent_outline_bytes,
		       f->shared ? "" : " private", f->missing ? " missing" : "");
	}
	for (int i = 0; i < s_count; i++) {
		const struct gui_preload_ledger_entry *e = &s_requests[i];

		tot.refs += e->file_struct_bytes;
		tot.parser += e->parser_bytes;
		tot.folders += e->folder_bytes;
		tot.private_outline += e->private_outline_bytes;
		tot.pins += e->pin_array_bytes;
		tot.catalog += e->catalog_bytes;
		tot.font_lists += e->font_list_bytes;
		printf("  %-34s %-9s rev=%u rdrs=%u parser=%zu folders=%zu refs=%zu "
		       "private=%u(%zu) pins=%zu catalog=%zu lists=%zu files=",
		       e->path, phase_name(e->phase), e->revision, e->readers, e->parser_bytes,
		       e->folder_bytes, e->file_struct_bytes, e->private_count,
		       e->private_outline_bytes, e->pin_array_bytes, e->catalog_bytes,
		       e->font_list_bytes);
		for (unsigned k = 0; k < e->file_count; k++)
			printf("%s%d", k ? "," : "", e->files[k]);
		printf("%s\n", e->failed ? " FAILED" : "");
	}
	tot.grand = tot.files + tot.prefix + tot.fixed_array + tot.fixed_outline +
		    tot.recent_outline + tot.refs + tot.parser + tot.folders + tot.private_outline +
		    tot.pins + tot.catalog + tot.font_lists + s_sum.unattributed_bytes;
	printf("totals: files=%zu prefix=%zu fixed=%zu(%zu+%zu) recent=%zu refs=%zu parser=%zu "
	       "folders=%zu private=%zu pins=%zu catalog=%zu lists=%zu unattr=%zu sum=%zu "
	       "stats.used=%zu\n",
	       tot.files, tot.prefix, tot.fixed_array + tot.fixed_outline, tot.fixed_array,
	       tot.fixed_outline, tot.recent_outline, tot.refs, tot.parser, tot.folders,
	       tot.private_outline, tot.pins, tot.catalog, tot.font_lists, s_sum.unattributed_bytes,
	       tot.grand, s_sum.stats.used);
	CHECK_EQ(s_count, (int)s_sum.total_live);
	CHECK_EQ(s_sum.file_count, s_sum.total_files);
	CHECK_EQ(s_sum.unattributed_bytes, 0);
	CHECK_EQ(tot.grand, s_sum.stats.used);
	CHECK_EQ(tot.grand, st.used);
	CHECK_EQ(s_sum.stats.live, st.live);
	return tot;
}

static const struct gui_preload_ledger_entry *request_named(const char *path)
{
	for (int i = 0; i < s_count; i++)
		if (!strcmp(s_requests[i].path, path + 2))
			return &s_requests[i];
	return NULL;
}

/* Number of staged entries for a path; *first receives the first one. */
static unsigned files_named(const char *path, const struct gui_preload_ledger_file **first)
{
	unsigned n = 0;

	*first = NULL;
	for (unsigned i = 0; i < s_sum.file_count; i++) {
		if (strcmp(s_files[i].path, path))
			continue;
		if (!n++)
			*first = &s_files[i];
	}
	return n;
}

static bool references(const struct gui_preload_ledger_entry *e, const char *path)
{
	for (unsigned k = 0; e && k < e->file_count; k++)
		if (e->files[k] >= 0 && !strcmp(s_files[e->files[k]].path, path))
			return true;
	return false;
}

/* Wait for the worker to finish with live requests left. */
static void settle(unsigned live)
{
	struct gui_preload_stats st;

	for (unsigned i = 0; i < 1000; i++) {
		gui_preload_stats(&st);
		if (st.live == live && !st.pending)
			break;
		osal_sleep_ms(2);
	}
	CHECK_EQ(st.live, live);
	CHECK_EQ(st.pending, 0);
}

/* After all releases nothing is staged and no slot is live. */
static void check_empty(const char *label)
{
	settle(0);
	snapshot(label);
	CHECK_EQ(s_sum.stats.used, 0);
	CHECK_EQ(s_sum.stats.live, 0);
	CHECK_EQ(s_count, 0);
	CHECK_EQ(s_sum.total_files, 0);
}

static bool direct_read(uint32_t at, uint8_t *buf, uint32_t n)
{
	struct fs_file_t f;
	bool ok;

	fs_file_t_init(&f);
	if (fs_open(&f, "/sys/" NOTO_PATH, FS_O_READ))
		return false;
	ok = !fs_seek(&f, at, FS_SEEK_SET) && fs_read(&f, buf, n) == (ssize_t)n;
	fs_close(&f);
	return ok;
}

/* Read each outline through the lease. A readable one must match the file
 * byte for byte; an unreadable one must ask for a retry. Returns failures. */
static unsigned check_glyphs(struct staged_file *lease, const uint32_t *cps, size_t n,
			     bool readable)
{
	static uint8_t got[OUTLINE_MAX], want[OUTLINE_MAX];
	unsigned bad = 0;

	for (size_t i = 0; i < n; i++) {
		uint32_t start, end;
		ssize_t r;
		bool ok;

		if (!stage_glyph_range(lease, cps[i], &start, &end) || end <= start ||
		    end - start > OUTLINE_MAX) {
			printf("  U+%04X: no outline range\n", (unsigned int)cps[i]);
			bad++;
			continue;
		}
		r = stage_read(lease, start, got, end - start);
		if (readable)
			ok = r == (ssize_t)(end - start) && direct_read(start, want, end - start) &&
			     !memcmp(got, want, end - start);
		else
			ok = r == -EAGAIN;
		if (!ok) {
			printf("  U+%04X at %u+%u: read %d, expected %s\n", (unsigned int)cps[i],
			       (unsigned int)start, (unsigned int)(end - start), (int)r,
			       readable ? "the file's bytes" : "-EAGAIN");
			bad++;
		}
	}
	return bad;
}

static const struct gui_preload_ledger_file *noto(void)
{
	const struct gui_preload_ledger_file *f;

	CHECK_EQ(files_named(NOTO_PATH, &f), 1);
	return f;
}

static struct staged_file *open_noto(void)
{
	off_t length = 0;
	struct staged_file *lease = stage_open(NOTO_PATH, resource_revision(), &length);

	CHECK(lease != NULL);
	return lease;
}

static enum gui_load wait_folders_ready(const void *owner, const char *path,
					const struct gui_folder **out)
{
	for (unsigned i = 0; i < 1000; i++) {
		enum gui_load r = gui_preload_folders(owner, path, out);

		if (r != GUI_LOADING)
			return r;
		osal_sleep_ms(2);
	}
	CHECK(false);
	return GUI_LOAD_FAILED;
}

/* Sharing replaces A0's duplication: two Settings pages, then a third
 * page with a second font, then every ledger category at once. */
static void shared_pages(void)
{
	int a = 0, b = 0, c = 0, dir = 0;
	enum gui_load ra, rb, rc;
	const struct gui_preload_ledger_entry *ea, *eb, *ec, *edir;
	const struct gui_preload_ledger_file *f, *fi, *f4;
	const struct gui_folder *folders = NULL;
	struct staged_file *lease;
	struct ledger_totals tot;
	size_t a0_v2;
	unsigned prefixes = 0;

	ra = gui_preload(&a, PAGE_A);
	rb = gui_preload(&b, PAGE_B);
	if (ra == GUI_LOADING)
		ra = wait_ready(&a, PAGE_A);
	if (rb == GUI_LOADING)
		rb = wait_ready(&b, PAGE_B);
	CHECK_EQ(ra, GUI_READY);
	CHECK_EQ(rb, GUI_READY);
	tot = snapshot("two concurrent Settings pages (about + datetime)");
	ea = request_named(PAGE_A);
	eb = request_named(PAGE_B);
	CHECK(ea && eb);
	CHECK(references(ea, NOTO_PATH));
	CHECK(references(eb, NOTO_PATH));
	CHECK(references(ea, INSTRUMENT_550_PATH));
	CHECK(references(eb, INSTRUMENT_550_PATH));
	/* Published requests keep no private outlines. */
	CHECK(ea && !ea->private_count && !ea->private_outline_bytes);
	CHECK(eb && !eb->private_count && !eb->private_outline_bytes);
	f = noto();
	CHECK(f && f->shared && f->refs >= 2);
	CHECK(f && f->prefix_bytes == NOTO_PREFIX_BYTES && f->fixed_count > 0);
	/* Version 2 resolves weight 500 to Noto w500 + Instrument Sans w550; Instrument w550 is
	 * also staged once and shared across both pages. */
	CHECK_EQ(files_named(INSTRUMENT_550_PATH, &fi), 1);
	CHECK(fi && fi->shared && fi->refs >= 2 && fi->prefix_bytes == INSTRUMENT_550_BYTES &&
	      !fi->fixed_count && !fi->fixed_array_bytes && !fi->fixed_outline_bytes);
	for (unsigned i = 0; i < s_sum.file_count; i++)
		prefixes += s_files[i].prefix_bytes == NOTO_PREFIX_BYTES;
	CHECK_EQ(prefixes, 1);
	/* Equivalent unshared A0 baseline for version 2: A0_TWO_PAGES_USED (two copies of Noto
	 * w500 + lang/en.txt + outlines) plus two copies of InstrumentSans-w550.ttf (37,073 B +
	 * entry struct each) plus the two requests' resolved font lists. Sharing saves at least
	 * one copy of Noto's prefix (91,669 B) and one copy of Instrument w550 (37,073 B). */
	a0_v2 = A0_TWO_PAGES_USED + 2u * (INSTRUMENT_550_BYTES + (fi ? fi->struct_bytes : 0u)) +
		tot.font_lists;
	printf("two pages: used=%zu, A0(v2) %zu, saved %d\n", s_sum.stats.used, a0_v2,
	       (int)(a0_v2 - s_sum.stats.used));
	CHECK(s_sum.stats.used + NOTO_PREFIX_BYTES + INSTRUMENT_550_BYTES <= a0_v2);

	rc = wait_ready(&c, PAGE_C);
	CHECK_EQ(rc, GUI_READY);
	snapshot("three concurrent pages (+ mixed Noto + InstrumentSans)");
	ec = request_named(PAGE_C);
	CHECK(references(ec, NOTO_PATH));
	CHECK(references(ec, INSTRUMENT_550_PATH));
	CHECK(references(ec, INSTRUMENT_PATH));
	CHECK(references(ec, NOTO_400_PATH));
	f = noto();
	CHECK(f && f->refs >= 3);
	CHECK_EQ(files_named(INSTRUMENT_550_PATH, &fi), 1);
	CHECK(fi && fi->refs >= 3);
	CHECK_EQ(files_named(INSTRUMENT_PATH, &fi), 1);
	CHECK(fi && fi->shared && fi->prefix_bytes == fi->length + 1u && !fi->fixed_count &&
	      !fi->fixed_array_bytes && !fi->fixed_outline_bytes);
	CHECK_EQ(files_named(NOTO_400_PATH, &f4), 1);
	CHECK(f4 && f4->shared && f4->prefix_bytes == NOTO_PREFIX_BYTES && f4->fixed_count > 0);

	/* A dynamic outline read and a folder listing fill the last categories. */
	lease = open_noto();
	if (lease) {
		int gr = GUI_LOADING;

		for (unsigned i = 0; i < 200; i++) {
			gr = stage_glyph(lease, 0x9F99u);
			if (gr == GUI_READY)
				break;
			osal_sleep_ms(2);
			stage_collect();
		}
		CHECK_EQ(gr, GUI_READY);
	}
	CHECK_EQ(wait_folders_ready(&dir, "S:test", &folders), GUI_READY);
	CHECK(folders != NULL);
	tot = snapshot("all categories (+ dynamic outline + folder listing)");
	CHECK(tot.files > 0);
	CHECK(tot.prefix > 0);
	CHECK(tot.fixed_array > 0);
	CHECK(tot.fixed_outline > 0);
	CHECK(tot.recent_outline > 0);
	CHECK(tot.refs > 0);
	CHECK(tot.parser > 0);
	CHECK(tot.folders > 0);
	CHECK(tot.pins > 0);
	edir = request_named("S:test");
	CHECK(edir && edir->folder_bytes > 0);
	if (lease)
		stage_close(lease);
	gui_preload_release(&dir);
	gui_preload_release(&c);
	gui_preload_release(&b);
	gui_preload_release(&a);
	check_empty("after the shared pages");
}

/*
 * The fixed set is the union of what live requests pinned. A lease taken
 * while the kept page was alone holds that page's request, so releasing
 * the other page frees exactly the outlines only it used.
 */
static void union_and_pins(bool release_b)
{
	const char *keep_path = release_b ? PAGE_A : PAGE_B;
	const char *drop_path = release_b ? PAGE_B : PAGE_A;
	const uint32_t *kept = release_b ? only_a : only_b;
	const uint32_t *dropped = release_b ? only_b : only_a;
	const struct gui_preload_ledger_file *f;
	struct staged_file *lease;
	unsigned alone_count = 0, union_count = 0;
	size_t alone_bytes = 0, union_bytes = 0;
	int keep = 0, drop = 0;

	printf("\n--- union and pins, releasing %s first ---\n", release_b ? "B" : "A");
	CHECK_EQ(wait_ready(&keep, keep_path), GUI_READY);
	lease = open_noto();
	if (!lease)
		return;
	snapshot("union: kept page alone");
	f = noto();
	if (f) {
		alone_count = f->fixed_count;
		alone_bytes = f->fixed_outline_bytes;
	}
	CHECK_EQ(check_glyphs(lease, dropped, ARRAY_SIZE(only_a), false), 0);

	CHECK_EQ(wait_ready(&drop, drop_path), GUI_READY);
	snapshot("union: both pages");
	f = noto();
	if (f) {
		union_count = f->fixed_count;
		union_bytes = f->fixed_outline_bytes;
	}
	CHECK(union_count > alone_count);
	if (s_union_count)
		CHECK_EQ(union_count, s_union_count);
	else
		s_union_count = union_count;
	CHECK_EQ(check_glyphs(lease, dropped, ARRAY_SIZE(only_a), true), 0);
	CHECK_EQ(check_glyphs(lease, kept, ARRAY_SIZE(only_a), true), 0);
	CHECK_EQ(check_glyphs(lease, both, ARRAY_SIZE(both), true), 0);

	gui_preload_release(&drop);
	settle(1);
	snapshot("union: after releasing the other page");
	f = noto();
	CHECK(f && f->fixed_count == alone_count);
	CHECK(f && f->fixed_outline_bytes == alone_bytes);
	printf("released page's exclusive outlines: %u, %zu bytes\n", union_count - alone_count,
	       union_bytes - alone_bytes);
	CHECK_EQ(check_glyphs(lease, kept, ARRAY_SIZE(only_a), true), 0);
	CHECK_EQ(check_glyphs(lease, both, ARRAY_SIZE(both), true), 0);
	CHECK_EQ(check_glyphs(lease, dropped, ARRAY_SIZE(only_a), false), 0);

	stage_close(lease);
	gui_preload_release(&keep);
	check_empty("union: all released");
}

/* A lease keeps its request's pins and the entry after the owner leaves. */
static void lease_outlives_request(void)
{
	const struct gui_preload_ledger_entry *ea;
	const struct gui_preload_ledger_file *f;
	struct staged_file *lease;
	int a = 0;

	CHECK_EQ(wait_ready(&a, PAGE_A), GUI_READY);
	lease = open_noto();
	if (!lease)
		return;
	gui_preload_release(&a);
	/* Give a wrong reap the time to reach the worker. */
	osal_sleep_ms(20);
	snapshot("lease outlives its request");
	ea = request_named(PAGE_A);
	CHECK(ea && ea->phase == GUI_PRELOAD_READY && ea->readers == 1);
	f = noto();
	CHECK(f && f->refs == 2 && f->fixed_count > 0);
	CHECK_EQ(check_glyphs(lease, only_a, ARRAY_SIZE(only_a), true), 0);
	CHECK_EQ(check_glyphs(lease, both, ARRAY_SIZE(both), true), 0);
	stage_close(lease);
	check_empty("lease closed");
}

/* Wait until the worker has used every credit and stopped at its next
 * read. False if it stops reading altogether. */
static bool gate_stopped(void)
{
	for (unsigned i = 0; i < 500; i++) {
		if (atomic_load(&read_gate.waiting) && !atomic_load(&read_gate.credits))
			return true;
		osal_sleep_ms(1);
	}
	return false;
}

/* Cancelling a READING request that already shares the font leaves the
 * READY request's data and pins as they were. */
static void cancel_while_reading(void)
{
	const struct gui_preload_ledger_entry *eb = NULL;
	const struct gui_preload_ledger_file *f;
	struct gui_preload_stats st;
	struct staged_file *lease;
	unsigned count = 0, refs = 0;
	size_t used, bytes = 0;
	bool sharing = false;
	uint32_t cancelled;
	int a = 0, b = 0;

	CHECK_EQ(wait_ready(&a, PAGE_A), GUI_READY);
	lease = open_noto();
	if (!lease)
		return;
	snapshot("cancel: before");
	used = s_sum.stats.used;
	cancelled = s_sum.stats.cancelled;
	f = noto();
	if (f) {
		count = f->fixed_count;
		bytes = f->fixed_outline_bytes;
		refs = f->refs;
	}
	atomic_store(&read_gate.hold, true);
	CHECK_EQ(gui_preload(&b, PAGE_B), GUI_LOADING);
	/* Let B read one block at a time until it references the shared font
	 * and has staged an outline of its own. */
	for (unsigned i = 0; i < 4000 && gate_stopped(); i++) {
		query();
		eb = request_named(PAGE_B);
		sharing = eb && references(eb, NOTO_PATH) && eb->private_count > 0;
		if (sharing)
			break;
		atomic_fetch_add(&read_gate.credits, 1);
	}
	snapshot("cancel: B reading with a shared font");
	eb = request_named(PAGE_B);
	CHECK(sharing);
	CHECK(eb && eb->phase == GUI_PRELOAD_READING);
	gui_preload_release(&b);
	atomic_store(&read_gate.hold, false);
	settle(1);
	snapshot("cancel: after");
	gui_preload_stats(&st);
	CHECK_EQ(st.cancelled, cancelled + 1);
	CHECK_EQ(s_sum.stats.used, used);
	f = noto();
	CHECK(f && f->fixed_count == count && f->fixed_outline_bytes == bytes && f->refs == refs);
	CHECK_EQ(check_glyphs(lease, only_a, ARRAY_SIZE(only_a), true), 0);
	CHECK_EQ(check_glyphs(lease, both, ARRAY_SIZE(both), true), 0);
	CHECK_EQ(check_glyphs(lease, only_b, ARRAY_SIZE(only_b), false), 0);
	stage_close(lease);
	gui_preload_release(&a);
	check_empty("cancel: all released");
}

/* The GUI thread reads A's outlines while the worker stages B against the
 * same entry. Every read returns the file's bytes. */
static void interleave(void)
{
	static uint8_t want[ARRAY_SIZE(only_a) + ARRAY_SIZE(both)][OUTLINE_MAX];
	static uint8_t got[OUTLINE_MAX];
	uint32_t cps[ARRAY_SIZE(only_a) + ARRAY_SIZE(both)];
	uint32_t start[ARRAY_SIZE(cps)], end[ARRAY_SIZE(cps)];
	unsigned rounds = 0, wrong = 0;
	enum gui_load state = GUI_LOADING;
	struct staged_file *lease;
	int a = 0, b = 0;

	memcpy(cps, only_a, sizeof(only_a));
	memcpy(cps + ARRAY_SIZE(only_a), both, sizeof(both));
	CHECK_EQ(wait_ready(&a, PAGE_A), GUI_READY);
	lease = open_noto();
	if (!lease)
		return;
	for (size_t i = 0; i < ARRAY_SIZE(cps); i++) {
		CHECK(stage_glyph_range(lease, cps[i], &start[i], &end[i]));
		CHECK(end[i] > start[i] && end[i] - start[i] <= OUTLINE_MAX);
		CHECK(direct_read(start[i], want[i], end[i] - start[i]));
	}
	atomic_store(&read_gate.delay_ms, 1);
	CHECK_EQ(gui_preload(&b, PAGE_B), GUI_LOADING);
	for (unsigned i = 0; i < 5000 && state == GUI_LOADING; i++) {
		for (size_t k = 0; k < ARRAY_SIZE(cps); k++) {
			uint32_t n = end[k] - start[k];

			if (stage_read(lease, start[k], got, n) != (ssize_t)n ||
			    memcmp(got, want[k], n))
				wrong++;
		}
		rounds++;
		state = gui_preload(&b, PAGE_B);
		osal_sleep_ms(1);
	}
	atomic_store(&read_gate.delay_ms, 0);
	printf("interleave: %u rounds of %u reads while B loaded, %u wrong\n", rounds,
	       (unsigned int)ARRAY_SIZE(cps), wrong);
	CHECK_EQ(state, GUI_READY);
	CHECK_EQ(wrong, 0);
	CHECK(rounds >= 10);
	CHECK_EQ(check_glyphs(lease, cps, ARRAY_SIZE(cps), true), 0);
	CHECK_EQ(check_glyphs(lease, only_b, ARRAY_SIZE(only_b), true), 0);
	stage_close(lease);
	gui_preload_release(&b);
	gui_preload_release(&a);
	check_empty("interleave: all released");
}

/* A new revision stages its own entry. The old one goes with its last
 * holder, here a lease. */
static void revision(void)
{
	const struct gui_preload_ledger_file *f;
	unsigned old = resource_revision(), seen = 0;
	struct staged_file *lease;
	int a = 0, x = 0;

	CHECK_EQ(wait_ready(&a, PAGE_A), GUI_READY);
	lease = open_noto();
	if (!lease)
		return;
	resource_changed();
	CHECK_EQ(wait_ready(&x, PAGE_B), GUI_READY);
	snapshot("revision: old and new");
	CHECK_EQ(files_named(NOTO_PATH, &f), 2);
	for (unsigned i = 0; i < s_sum.file_count; i++) {
		if (strcmp(s_files[i].path, NOTO_PATH))
			continue;
		CHECK_EQ(s_files[i].prefix_bytes, NOTO_PREFIX_BYTES);
		seen |= s_files[i].revision == old ? 1u : 0u;
		seen |= s_files[i].revision == old + 1 ? 2u : 0u;
	}
	CHECK_EQ(seen, 3);
	gui_preload_release(&a);
	osal_sleep_ms(20);
	snapshot("revision: old request released, lease open");
	CHECK_EQ(files_named(NOTO_PATH, &f), 2);
	CHECK_EQ(check_glyphs(lease, only_a, ARRAY_SIZE(only_a), true), 0);
	stage_close(lease);
	settle(1);
	snapshot("revision: lease closed");
	CHECK_EQ(files_named(NOTO_PATH, &f), 1);
	CHECK(f && f->revision == old + 1);
	gui_preload_release(&x);
	check_empty("revision: all released");
}

/* A version 2 page resolves its fonts on the worker: the catalog it read is the worker's by
 * READY and the lists it keeps are the request's, shared files included, until the last lease. */
static void version2_lists(void)
{
	static const char *const latin = "fonts/instrument-sans/InstrumentSans-w400.ttf";
	static const char *const noto = "fonts/noto-sans-sc/NotoSansSC-w400-gb2312.ttf";
	const struct gui_preload_ledger_entry *e;
	const struct gui_preload_ledger_file *f;
	struct staged_file *lease;
	const struct stage_font_list *lists;
	struct ledger_totals tot;
	unsigned count = 0;
	int a = 0;

	CHECK_EQ(wait_ready(&a, V2_PAGE), GUI_READY);
	tot = snapshot("version 2: ready");
	e = request_named(V2_PAGE);
	CHECK(e && !e->failed);
	CHECK_EQ(e->catalog_bytes, 0);
	CHECK_EQ(tot.catalog, 0);
	CHECK(e && e->font_list_bytes > 0);
	CHECK_EQ(tot.font_lists, e ? e->font_list_bytes : 1);
	CHECK_EQ(files_named(latin, &f), 1);
	CHECK(f && f->shared);
	CHECK_EQ(files_named(noto, &f), 1);
	CHECK(f && f->shared && f->prefix_bytes > 0);
	CHECK(references(e, latin) && references(e, noto));
	CHECK(stage_document(V2_PAGE + 2, resource_revision(), &lease));
	lists = stage_fonts(lease, &count);
	CHECK(lists && count == 1);
	gui_preload_release(&a);
	osal_sleep_ms(20);
	snapshot("version 2: request released, lease open");
	e = request_named(V2_PAGE);
	CHECK(e && e->phase == GUI_PRELOAD_READY && e->readers == 1);
	CHECK(lists && !strcmp(lists[0].faces[0].path, "S:fonts/instrument-sans/"
						       "InstrumentSans-w400.ttf"));
	stage_close(lease);
	check_empty("version 2: lease closed");
}

/* Open a page, wait for it, let it go, and return how many font catalogs that read */
static unsigned catalogs_read(const char *page)
{
	struct gui_preload_stats before, after;
	int owner = 0;

	gui_preload_stats(&before);
	CHECK_EQ(wait_ready(&owner, page), GUI_READY);
	gui_preload_release(&owner);
	settle(0);
	gui_preload_stats(&after);
	CHECK(after.catalog_bytes > 0);
	return after.catalog_reads - before.catalog_reads;
}

/* The worker reads a font catalog once for the system's pages and once for a face's, however
 * often and in whatever order they open, and again after the resources or the language change.
 * The old ones are freed then: as many bytes are kept as before. */
static void catalog_kept(void)
{
	struct gui_preload_stats st;
	char language[8];
	size_t kept;

	check_empty("kept catalog: before");
	catalogs_read(V2_PAGE);
	catalogs_read(FACE_PAGE);
	gui_preload_stats(&st);
	kept = st.catalog_bytes;
	for (int i = 0; i < 3; i++) {
		CHECK_EQ(catalogs_read(V2_PAGE), 0);
		CHECK_EQ(catalogs_read(FACE_PAGE), 0);
	}
	resource_changed();
	CHECK_EQ(catalogs_read(V2_PAGE), 1);
	CHECK_EQ(catalogs_read(FACE_PAGE), 1);
	CHECK_EQ(catalogs_read(V2_PAGE), 0);
	gui_preload_stats(&st);
	CHECK_EQ(st.catalog_bytes, kept);
	snprintf(language, sizeof(language), "%s", text_language());
	text_set_language(strcmp(language, "zh") ? "zh" : "en");
	CHECK_EQ(catalogs_read(V2_PAGE), 1);
	CHECK_EQ(catalogs_read(V2_PAGE), 0);
	text_set_language(language);
	CHECK_EQ(catalogs_read(V2_PAGE), 1);
	check_empty("kept catalog: all released");
}

/* A version 2 request released while the worker reads its font catalog keeps nothing of it: the
 * next page reads it from the start. */
static void cancel_catalog(void)
{
	const struct gui_preload_ledger_entry *e;
	struct gui_preload_stats before, st;
	int a = 0;

	resource_changed();
	check_empty("cancel catalog: before");
	gui_preload_stats(&before);
	atomic_store(&read_gate.hold, true);
	CHECK_EQ(gui_preload(&a, V2_PAGE), GUI_LOADING);
	for (unsigned i = 0; i < 4000 && gate_stopped(); i++) {
		query();
		e = request_named(V2_PAGE);
		if (e && e->catalog_bytes > 0)
			break;
		atomic_fetch_add(&read_gate.credits, 1);
	}
	snapshot("cancel catalog: reading");
	e = request_named(V2_PAGE);
	CHECK(e && e->phase == GUI_PRELOAD_READING);
	CHECK(e && e->catalog_bytes > 0);
	gui_preload_release(&a);
	atomic_store(&read_gate.hold, false);
	settle(0);
	gui_preload_stats(&st);
	CHECK_EQ(st.used, before.used);
	CHECK_EQ(st.catalog_reads, before.catalog_reads);
	check_empty("cancel catalog: all released");
	CHECK_EQ(catalogs_read(V2_PAGE), 1);
}

/* A version 2 request released while the worker resolves its fonts discards the lists it has
 * built: nothing of them stays in the ledger, and staging returns to its baseline. The gate
 * holds the worker at its next read once a list is built, after the catalog is there, so the
 * release lands in the resolution, before the font files are staged. */
static void cancel_version2_while_resolving(void)
{
	const struct gui_preload_ledger_entry *e;
	struct gui_preload_stats st;
	size_t used;
	uint32_t cancelled;
	int a = 0;

	check_empty("cancel version 2: before");
	used = s_sum.stats.used;
	cancelled = s_sum.stats.cancelled;
	atomic_store(&read_gate.hold, true);
	CHECK_EQ(gui_preload(&a, V2_PAGE), GUI_LOADING);
	/* Let the worker read one block at a time until it has resolved a list */
	for (unsigned i = 0; i < 4000 && gate_stopped(); i++) {
		query();
		e = request_named(V2_PAGE);
		if (e && e->font_list_bytes > 0)
			break;
		atomic_fetch_add(&read_gate.credits, 1);
	}
	snapshot("cancel version 2: resolving");
	e = request_named(V2_PAGE);
	CHECK(e && e->phase == GUI_PRELOAD_READING);
	CHECK(e && e->font_list_bytes > 0);
	gui_preload_release(&a);
	atomic_store(&read_gate.hold, false);
	settle(0);
	snapshot("cancel version 2: after");
	gui_preload_stats(&st);
	CHECK_EQ(st.cancelled, cancelled + 1);
	CHECK_EQ(st.used, used);
	for (int i = 0; i < s_count; i++) {
		CHECK_EQ(s_requests[i].catalog_bytes, 0);
		CHECK_EQ(s_requests[i].font_list_bytes, 0);
	}
	check_empty("cancel version 2: all released");
}

/* A Repeat's source is staged as a shared dependency of its request and released with it: after
 * the plan's lease, which keeps it as it keeps the document, and with a request the source or
 * the child failed, whose document is gone at once; a source the system does not have is
 * missing to its request, which keeps its document until it is released, as for any other
 * dependency that cannot be staged */
static void repeat_sources(void)
{
	static const struct {
		const char *page, *source;
		bool kept;
	} failing[] = {
		{ REPEAT_MANY, REPEAT_MANY_SOURCE, false },
		{ REPEAT_UNKNOWN, REPEAT_SOURCE, false },
		{ REPEAT_MISSING, REPEAT_NO_SOURCE, true },
	};
	const struct gui_preload_ledger_entry *e;
	const struct gui_preload_ledger_file *f;
	struct staged_file *lease = NULL;
	int a = 0;

	CHECK_EQ(wait_ready(&a, REPEAT_PAGE), GUI_READY);
	snapshot("repeat: ready");
	e = request_named(REPEAT_PAGE);
	CHECK(e && !e->failed && references(e, REPEAT_SOURCE));
	CHECK_EQ(files_named(REPEAT_SOURCE, &f), 1);
	CHECK(f && f->shared && f->prefix_bytes > 0);
	CHECK(stage_document(REPEAT_PAGE + 2, resource_revision(), &lease));
	gui_preload_release(&a);
	osal_sleep_ms(20);
	snapshot("repeat: request released, lease open");
	e = request_named(REPEAT_PAGE);
	CHECK(e && e->phase == GUI_PRELOAD_READY && e->readers == 1);
	CHECK_EQ(files_named(REPEAT_SOURCE, &f), 1);
	if (lease)
		stage_close(lease);
	check_empty("repeat: lease closed");

	for (size_t i = 0; i < ARRAY_SIZE(failing); i++) {
		CHECK_EQ(wait_ready(&a, failing[i].page), GUI_LOAD_FAILED);
		snapshot("repeat: failed");
		e = request_named(failing[i].page);
		CHECK(e && e->failed && references(e, failing[i].source));
		CHECK(e && (e->parser_bytes > 0) == failing[i].kept);
		gui_preload_release(&a);
		check_empty("repeat: failed request released");
	}
}

/* A Repeat's page released while the worker stages its source, then once it has read the source
 * and expanded the page, at the next read after: the source, the document and its copies go
 * with the request, and staging returns to its baseline */
static void cancel_repeat(void)
{
	const struct gui_preload_ledger_entry *e;
	struct gui_preload_stats st;
	uint32_t cancelled;
	size_t used;
	int a = 0;

	for (int expanded = 0; expanded < 2; expanded++) {
		/* The parser's bytes when the request first has the source: the document as read,
		 * which its copies add to */
		size_t parsed = 0;
		bool there = false;

		check_empty("cancel repeat: before");
		used = s_sum.stats.used;
		cancelled = s_sum.stats.cancelled;
		atomic_store(&read_gate.hold, true);
		CHECK_EQ(gui_preload(&a, REPEAT_PAGE), GUI_LOADING);
		/* One read at a time until the request has the source, which it reads next, or
		 * until the page has its copies */
		for (unsigned i = 0; i < 4000 && gate_stopped(); i++) {
			query();
			e = request_named(REPEAT_PAGE);
			if (e && references(e, REPEAT_SOURCE)) {
				if (!parsed)
					parsed = e->parser_bytes;
				there = !expanded || e->parser_bytes > parsed;
				if (there)
					break;
			}
			atomic_fetch_add(&read_gate.credits, 1);
		}
		snapshot(expanded ? "cancel repeat: expanded" :
				    "cancel repeat: staging the source");
		e = request_named(REPEAT_PAGE);
		CHECK(there);
		CHECK(e && e->phase == GUI_PRELOAD_READING);
		CHECK(e && e->parser_bytes > 0);
		gui_preload_release(&a);
		atomic_store(&read_gate.hold, false);
		settle(0);
		gui_preload_stats(&st);
		CHECK_EQ(st.cancelled, cancelled + 1);
		CHECK_EQ(st.used, used);
		check_empty("cancel repeat: all released");
	}
}

void test_staging(void)
{
	struct gui_preload_stats initial;

	read_gate.exempt = k_current_get();
	gui_preload_stats(&initial);
	CHECK_EQ(initial.used, 0);
	CHECK_EQ(initial.live, 0);
	shared_pages();
	union_and_pins(true);
	union_and_pins(false);
	lease_outlives_request();
	cancel_while_reading();
	interleave();
	revision();
	version2_lists();
	catalog_kept();
	cancel_catalog();
	cancel_version2_while_resolving();
	repeat_sources();
	cancel_repeat();
	check_empty("final");
	read_gate.exempt = NULL;
}

/* Wait for the worker without polling a request or collecting a glyph: the GUI thread observes
 * nothing meanwhile. */
static bool wait_settled(void)
{
	for (unsigned i = 0; i < 1000; i++) {
		if (gui_preload_settled())
			return true;
		osal_sleep_ms(2);
	}
	return false;
}

/*
 * gui_preload_settled() counts what the worker owes and not what waits for the GUI thread. The
 * gate holds the worker at its next read for a request and for a glyph. A release and the last
 * drop of an entry are checked before the runner sleeps: it outranks the worker, which has not
 * run since.
 */
void test_staging_settled(void)
{
	const struct gui_preload_ledger_entry *e;
	struct staged_file *lease, *entry = NULL;
	struct gui_preload_stats st;
	off_t length = 0;
	int a = 0, b = 0;

	read_gate.exempt = k_current_get();
	check_empty("settled: before");
	CHECK(gui_preload_settled());

	/* A request the worker is reading, then one it has read that nobody polled. */
	atomic_store(&read_gate.hold, true);
	CHECK_EQ(gui_preload(&a, PAGE_A), GUI_LOADING);
	CHECK(gate_stopped());
	CHECK(!gui_preload_settled());
	atomic_store(&read_gate.hold, false);
	CHECK(wait_settled());
	query();
	e = request_named(PAGE_A);
	CHECK(e && e->phase == GUI_PRELOAD_READY);
	/* publish() has not merged its outlines: the GUI thread has not observed it */
	CHECK(e && e->private_count > 0);
	CHECK_EQ(gui_preload(&a, PAGE_A), GUI_READY);
	CHECK(gui_preload_settled());

	/* A request cancelled while the worker reads it, until the worker clears it. */
	atomic_store(&read_gate.hold, true);
	CHECK_EQ(gui_preload(&b, PAGE_B), GUI_LOADING);
	CHECK(gate_stopped());
	gui_preload_release(&b);
	query();
	e = request_named(PAGE_B);
	CHECK(e && e->phase == GUI_PRELOAD_CANCELLED);
	CHECK(!gui_preload_settled());
	atomic_store(&read_gate.hold, false);
	CHECK(wait_settled());
	query();
	CHECK(request_named(PAGE_B) == NULL);

	/* A glyph read while queued, then read but not collected. */
	lease = open_noto();
	CHECK(lease != NULL);
	entry = stage_open_entry(NOTO_PATH, resource_revision(), &length);
	CHECK(entry != NULL);
	atomic_store(&read_gate.hold, true);
	CHECK_EQ(stage_glyph(lease, 0x9F99u), GUI_LOADING);
	CHECK(gate_stopped());
	CHECK(!gui_preload_settled());
	atomic_store(&read_gate.hold, false);
	CHECK(wait_settled());
	/* Still a transfer: stage_collect() has not adopted the outline */
	CHECK_EQ(stage_glyph(lease, 0x9F99u), GUI_LOADING);
	CHECK(stage_collect());
	CHECK_EQ(stage_glyph(lease, 0x9F99u), GUI_READY);
	CHECK(gui_preload_settled());
	stage_close(lease);

	/* A released request the worker reaps. */
	gui_preload_release(&a);
	CHECK(!gui_preload_settled());
	CHECK(wait_settled());
	query();
	CHECK(request_named(PAGE_A) == NULL);

	/* The last drop of an entry, handed to the worker to free. */
	stage_close(entry);
	gui_preload_stats(&st);
	CHECK(st.pending > 0);
	CHECK(!gui_preload_settled());
	CHECK(wait_settled());
	check_empty("settled: all released");
	CHECK(gui_preload_settled());
	read_gate.exempt = NULL;
}

#endif /* CONFIG_JANUS_PRELOAD_LEDGER */
