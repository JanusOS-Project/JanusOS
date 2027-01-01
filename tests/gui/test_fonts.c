// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: font faces shared by every page, and the views labels use. Two pages with the same
 * file and size share one face; a view forwards the bitmap and release of a glyph to the face
 * that answered it and draws exactly as LVGL's fallback chain did; an idle face holds only an
 * entry lease on its staged file, and the worker closes that file when the face goes.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/preload.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "resources/path.h"
#include "zephyr/preload.h"
#include "zephyr/sysfs.h"

#include "lvgl.h"
#include "src/misc/cache/lv_cache_entry.h"

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <string.h>

#define PAGE_A	 "S:test/xml/fonts_share_a.xml"
#define PAGE_B	 "S:test/xml/fonts_share_b.xml"
#define PAGE_MIX "S:test/xml/fonts_mixed.xml"
/* Loose copies used by direct font-manager tests (no page) */
#define NOTO	   "S:fonts/test/NotoSansSC-w500-gb2312.ttf"
#define INSTRUMENT "S:fonts/test/InstrumentSans-w400.ttf"
/* Catalog files resolved by the version 2 pages */
#define CAT_NOTO_400 "S:fonts/noto-sans-sc/NotoSansSC-w400-gb2312.ttf"
#define CAT_NOTO_500 "S:fonts/noto-sans-sc/NotoSansSC-w500-gb2312.ttf"
#define CAT_INST_400 "S:fonts/instrument-sans/InstrumentSans-w400.ttf"
#define CAT_INST_550 "S:fonts/instrument-sans/InstrumentSans-w550.ttf"
/* Noto Sans SC's tables before glyf: what a second staging of the file would read again */
#define NOTO_PREFIX 91668u
#define HAN	    "\xE8\xAE\xBE\xE7\xBD\xAE"
#define ASCII	    "Settings 2026"
/* The same Noto Sans SC file read straight from littlefs, not through S: */
#define NOTO_DIRECT "T:/sys/fonts/test/NotoSansSC-w500-gb2312.ttf"

int __real_fs_close(struct fs_file_t *file);
int __wrap_fs_close(struct fs_file_t *file);

/* Closes seen while watching, by the runner, which is the gui thread, and by other threads */
static struct {
	bool watch;
	const void *runner;
	unsigned gui, other;
} s_close;

int __wrap_fs_close(struct fs_file_t *file)
{
	if (s_close.watch) {
		if (k_current_get() == s_close.runner)
			s_close.gui++;
		else
			s_close.other++;
	}
	return __real_fs_close(file);
}

static const lv_font_t *font_of(lv_obj_t *page, const char *name)
{
	return lv_obj_get_style_text_font(lv_obj_find_by_name(page, name), LV_PART_MAIN);
}

/* Turn the gui until the worker has nothing pending, and staging is at used bytes unless
 * used is SIZE_MAX. */
static bool settle(size_t used)
{
	struct gui_preload_stats st;

	for (unsigned i = 0; i < 1000; i++) {
		gui_step();
		gui_preload_stats(&st);
		if ((used == SIZE_MAX || st.used == used) && !st.pending)
			return true;
		osal_sleep_ms(2);
	}
	printf("  staging at %u bytes, %u pending, expected %u\n", (unsigned int)st.used,
	       st.pending, (unsigned int)used);
	return false;
}

/* As settle(), with the outlines that are kept for the next page let go first. */
static bool settle_bare(size_t used)
{
	bool settled = settle(SIZE_MAX);

	stage_trim();
	return settle(used) && settled;
}

/* ---------------------------------------------------------------- sharing */

static lv_obj_t *s_page_a, *s_page_b;

/* Two pages with Noto Sans SC at 21 px share its face and, with the same key, its view. A
 * second size is a second face. */
static void check_sharing(lv_obj_t *scr, const struct gui_font_stats *base)
{
	struct gui_font_stats st;
	const lv_font_t *a, *b, *big;

	CHECK_EQ(test_component("t_share_a", PAGE_A), 0);
	s_page_a = loader_create(scr, "t_share_a");
	CHECK(s_page_a != NULL);
	gui_font_stats(&st);
	/* t_noto (noto-sans-sc w500 @ 21) appends instrument-sans nearest weight 550 @ 21:
	 * 2 faces in 1 view. */
	CHECK_EQ(st.faces_live, base->faces_live + 2);
	CHECK_EQ(st.views, base->views + 1);
	CHECK_EQ(st.created, base->created + 2);

	CHECK_EQ(test_component("t_share_b", PAGE_B), 0);
	s_page_b = loader_create(scr, "t_share_b");
	CHECK(s_page_b != NULL);
	if (!s_page_a || !s_page_b)
		return;
	gui_font_stats(&st);
	/* 21 px shares both faces and its view across pages; 34 px adds 2 faces (Noto w500 +
	 * Instrument w550) and 1 view -> 4 faces, 2 views total. */
	CHECK_EQ(st.faces_live, base->faces_live + 4);
	CHECK_EQ(st.created, base->created + 4);
	CHECK_EQ(st.views, base->views + 2);
	a = font_of(s_page_a, "text");
	b = font_of(s_page_b, "text");
	big = font_of(s_page_b, "big");
	CHECK(a == b);
	CHECK(a != big);
	/* Each list has 2 faces: Noto Sans SC w500 followed by Instrument Sans w550. */
	CHECK_EQ(font_view_faces(a), 2);
	CHECK(font_view_face(a, 0) != font_view_face(big, 0));
	CHECK(font_view_face(a, 1) != font_view_face(big, 1));
	CHECK(a->fallback == NULL && big->fallback == NULL);
	printf("sharing: %u faces, %u views for two pages\n", st.faces_live - base->faces_live,
	       st.views - base->views);
}

/* Page A goes while B still draws with the face: the face stays. Then B goes: idle. */
static void check_shared_lifetime(const struct gui_font_stats *base)
{
	struct gui_font_stats before, st;
	lv_font_glyph_dsc_t g;

	if (!s_page_a || !s_page_b)
		return;
	gui_font_stats(&before);
	lv_obj_delete(s_page_a);
	loader_component_drop("t_share_a");
	gui_font_stats(&st);
	CHECK_EQ(st.faces_live, before.faces_live);
	CHECK_EQ(st.destroyed, before.destroyed);
	CHECK_EQ(st.views, before.views);
	CHECK(lv_font_get_glyph_dsc(font_of(s_page_b, "text"), &g, 0x65F6, 0));
	loader_capture_begin();
	lv_obj_invalidate(s_page_b);
	lv_refr_now(NULL);
	CHECK_EQ(loader_capture_end(), 0);

	lv_obj_delete(s_page_b);
	loader_component_drop("t_share_b");
	gui_font_stats(&st);
	CHECK_EQ(st.faces_live, base->faces_live);
	/* 2 sizes (21, 34) x 2 files (Noto w500, Instrument w550) = 4 idle faces. */
	CHECK_EQ(st.faces_idle, base->faces_idle + 4);
	CHECK_EQ(st.views, base->views);
	CHECK_EQ(st.destroyed, before.destroyed);
}

#ifdef CONFIG_JANUS_PRELOAD_LEDGER
static struct gui_preload_ledger_entry s_requests[GUI_PRELOAD_LEDGER_MAX_SLOTS];
static struct gui_preload_ledger_file s_files[GUI_PRELOAD_LEDGER_MAX_ENTRIES];
static struct gui_preload_ledger_summary s_sum;
static int s_count;

/* The first staged entry of an S: path, or NULL; *n counts them */
static const struct gui_preload_ledger_file *ledger_file(const char *path, unsigned *n)
{
	const struct gui_preload_ledger_file *found = NULL;

	s_count = gui_preload_ledger(s_requests, ARRAY_SIZE(s_requests), s_files,
				     ARRAY_SIZE(s_files), &s_sum);
	*n = 0;
	for (unsigned i = 0; i < s_sum.file_count; i++)
		if (!strcmp(s_files[i].path, path + 2) && !(*n)++)
			found = &s_files[i];
	return found;
}

static bool request_live(const char *path)
{
	for (int i = 0; i < s_count; i++)
		if (!strcmp(s_requests[i].path, path + 2))
			return true;
	return false;
}

/* An idle face keeps no request, and a new page for its file shares the staged entry the
 * face keeps instead of reading the file again, and the outlines of its text, which outlive
 * the page too until the room is asked for. */
static void check_idle_staging(void)
{
	const struct gui_preload_ledger_file *f;
	struct gui_preload_stats st;
	unsigned n, read, outlines;
	int owner = 0;

	CHECK(settle(SIZE_MAX));
	f = ledger_file(CAT_NOTO_500, &n);
	gui_preload_stats(&st);
	printf("idle face: %u live requests, Noto refs %u leases %u, %u bytes staged\n", st.live,
	       f ? f->refs : 0, f ? f->leases : 0, (unsigned int)st.used);
	CHECK_EQ(st.live, 0);
	CHECK(!request_live(PAGE_A) && !request_live(PAGE_B));
	CHECK_EQ(n, 1);
	CHECK(f && f->set_count > 0 && f->idle_sets == f->set_count);
	CHECK(f && f->refs == 1 + f->set_count && f->leases == 1);
	CHECK(f && f->prefix_bytes == NOTO_PREFIX + 1);

	outlines = st.outlines_read;
	read = atomic_load(&test_read_bytes);
	CHECK_EQ(wait_ready(&owner, PAGE_A), GUI_READY);
	read = atomic_load(&test_read_bytes) - read;
	f = ledger_file(CAT_NOTO_500, &n);
	printf("page again: %u bytes read, Noto refs %u\n", read, f ? f->refs : 0);
	CHECK_EQ(n, 1);
	CHECK(f && f->refs == 2 + f->set_count && f->leases == 1);
	CHECK(read < NOTO_PREFIX / 2);
	CHECK_EQ(s_sum.stats.outlines_read, outlines);
	gui_preload_release(&owner);
	CHECK(settle(st.used));
	/* The face keeps the file without them */
	CHECK(stage_trim());
	f = ledger_file(CAT_NOTO_500, &n);
	CHECK(f && f->refs == 1 && f->leases == 1 && !f->set_count);
}
#endif

/* Idle faces keep no request slot. Evicting them drops the entry lease, the last reference to
 * the file once the pages' requests are gone. The worker, never the gui thread, frees the entry
 * and closes the file it streamed outlines from. */
static void check_evict(const struct gui_preload_stats *initial)
{
	struct gui_font_stats before, st;
	struct gui_preload_stats now;

	CHECK(settle(SIZE_MAX));
	gui_preload_stats(&now);
	CHECK_EQ(now.live, initial->live);
	gui_font_stats(&before);
	CHECK(before.faces_idle > 0);
	s_close.watch = true;
	s_close.gui = 0;
	s_close.other = 0;
	font_trim();
	CHECK(settle(initial->used));
	s_close.watch = false;
	gui_font_stats(&st);
	CHECK_EQ(st.faces_idle, 0);
	CHECK_EQ(st.evicted, before.evicted + before.faces_idle);
	printf("evicted: closes on the gui thread %u, elsewhere %u\n", s_close.gui, s_close.other);
	CHECK_EQ(s_close.gui, 0);
	CHECK(s_close.other >= 1);
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	{
		unsigned n;

		ledger_file(CAT_NOTO_500, &n);
		CHECK_EQ(n, 0);
		ledger_file(CAT_INST_550, &n);
		CHECK_EQ(n, 0);
	}
#endif
}

/* ---------------------------------------------------------------- views */

/* Bitmap and release reach a face with the face as resolved_font and its own glyph id: what
 * TinyTTF reads. Count acquired and released cache entries. */
static struct spy {
	lv_font_t *face;
	const void *(*bitmap)(lv_font_glyph_dsc_t *g, lv_draw_buf_t *buf);
	void (*release)(const lv_font_t *font, lv_font_glyph_dsc_t *g);
	unsigned acquired, released;
} s_spy[2];
static unsigned s_wrong;

static struct spy *spy_of(const lv_font_t *font)
{
	for (size_t i = 0; i < ARRAY_SIZE(s_spy); i++)
		if (s_spy[i].face && s_spy[i].face == font)
			return &s_spy[i];
	return NULL;
}

static const void *spy_bitmap(lv_font_glyph_dsc_t *g, lv_draw_buf_t *buf)
{
	struct spy *s = spy_of(g->resolved_font);
	const void *bitmap;

	/* Not the face: TinyTTF would read a view as its own descriptor */
	if (!s || g->gid.index >> 24) {
		s_wrong++;
		return NULL;
	}
	bitmap = s->bitmap(g, buf);
	if (g->entry)
		s->acquired++;
	return bitmap;
}

static void spy_release(const lv_font_t *font, lv_font_glyph_dsc_t *g)
{
	struct spy *s = spy_of(font);

	if (!s || g->resolved_font != font || g->gid.index >> 24) {
		s_wrong++;
		return;
	}
	/* The draw holds its entry until here */
	if (g->entry && lv_cache_entry_get_ref(g->entry) < 1)
		s_wrong++;
	s->release(font, g);
	if (!g->entry)
		s->released++;
}

static void spy(const lv_font_t *view, bool on)
{
	for (unsigned i = 0; i < ARRAY_SIZE(s_spy); i++) {
		struct spy *s = &s_spy[i];

		if (on) {
			/* White box: the faces are the manager's TinyTTF fonts */
			s->face = (lv_font_t *)font_view_face(view, i);
			if (!s->face)
				continue;
			s->bitmap = s->face->get_glyph_bitmap;
			s->release = s->face->release_glyph;
			s->face->get_glyph_bitmap = spy_bitmap;
			s->face->release_glyph = spy_release;
		} else if (s->face) {
			s->face->get_glyph_bitmap = s->bitmap;
			s->face->release_glyph = s->release;
			s->face = NULL;
		}
	}
}

/* Snapshots of two labels, byte for byte. False also for an empty image. */
static bool same_pixels(lv_obj_t *a, lv_obj_t *b)
{
	lv_draw_buf_t *x, *y;
	bool same, inked = false;

	lv_obj_update_layout(a);
	lv_obj_update_layout(b);
	x = lv_snapshot_take(a, LV_COLOR_FORMAT_ARGB8888);
	y = lv_snapshot_take(b, LV_COLOR_FORMAT_ARGB8888);
	same = x && y && x->header.w == y->header.w && x->header.h == y->header.h &&
	       x->header.stride == y->header.stride &&
	       !memcmp(x->data, y->data, x->header.stride * x->header.h);
	for (uint32_t i = 3; x && i < x->header.stride * x->header.h; i += 4)
		inked |= x->data[i] != 0;
	printf("  pixels: %dx%d and %dx%d, %s, %s\n", x ? (int)x->header.w : -1,
	       x ? (int)x->header.h : -1, y ? (int)y->header.w : -1, y ? (int)y->header.h : -1,
	       same ? "same" : "DIFFERENT", inked ? "inked" : "BLANK");
	if (x)
		lv_draw_buf_destroy(x);
	if (y)
		lv_draw_buf_destroy(y);
	return same && inked;
}

static lv_obj_t *label(lv_obj_t *scr, const lv_font_t *font, const char *text)
{
	lv_obj_t *l = lv_label_create(scr);

	lv_obj_set_pos(l, 4, 100);
	lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
	lv_label_set_text(l, text);
	return l;
}

/* The view of Instrument Sans and Noto Sans SC draws exactly what the fallback chain of two
 * TinyTTF fonts drew: mixed text, and text the fallback face draws alone. A view's line box is
 * the envelope of its faces, so the reference chain takes the same line box. */
static void check_pixels(lv_obj_t *scr, const lv_font_t *view)
{
	static const char *const texts[] = { "Settings " HAN " 2026", HAN };
	lv_font_t *chain[2];
	int32_t ascent, base;

	chain[0] = lv_tiny_ttf_create_file(CAT_INST_400, 24);
	chain[1] = lv_tiny_ttf_create_file(CAT_NOTO_400, 24);
	CHECK(chain[0] && chain[1]);
	if (!chain[0] || !chain[1])
		goto out;
	chain[0]->fallback = chain[1];
	ascent = MAX(chain[0]->line_height - chain[0]->base_line,
		     chain[1]->line_height - chain[1]->base_line);
	base = MAX(chain[0]->base_line, chain[1]->base_line);
	CHECK_EQ(view->line_height, ascent + base);
	CHECK_EQ(view->base_line, base);
	chain[0]->base_line = base;
	chain[0]->line_height = ascent + base;
	for (size_t i = 0; i < ARRAY_SIZE(texts); i++) {
		lv_obj_t *a = label(scr, view, texts[i]);
		lv_obj_t *b = label(scr, chain[0], texts[i]);

		CHECK(same_pixels(a, b));
		lv_obj_delete(a);
		lv_obj_delete(b);
	}
out:
	lv_tiny_ttf_destroy(chain[0]);
	lv_tiny_ttf_destroy(chain[1]);
}

/* The face's index rides in gid.index. Drawing again and again acquires and releases each
 * cache entry once and leaves LVGL's heap as it was. */
static void check_forwarding(lv_obj_t *scr, const lv_font_t *view)
{
	lv_mem_monitor_t warm, after;
	lv_font_glyph_dsc_t g;
	lv_obj_t *l;

	memset(&g, 0, sizeof(g));
	CHECK(lv_font_get_glyph_dsc(view, &g, 0x8BBE, 0));
	CHECK(g.resolved_font == view);
	CHECK_EQ(g.gid.index >> 24, 1);
	CHECK(g.gid.index & 0xffffff);
	memset(&g, 0, sizeof(g));
	CHECK(lv_font_get_glyph_dsc(view, &g, 'S', 'e'));
	CHECK(g.resolved_font == view);
	CHECK_EQ(g.gid.index >> 24, 0);

	l = label(scr, view, "Settings " HAN " 2026");
	for (unsigned i = 0; i < ARRAY_SIZE(s_spy); i++) {
		s_spy[i].acquired = 0;
		s_spy[i].released = 0;
	}
	for (unsigned i = 0; i < 3; i++) {
		lv_obj_invalidate(l);
		lv_refr_now(NULL);
	}
	lv_mem_monitor(&warm);
	for (unsigned i = 0; i < 50; i++) {
		lv_obj_invalidate(l);
		lv_refr_now(NULL);
	}
	lv_mem_monitor(&after);
	printf("forwarding: face 0 %u/%u, face 1 %u/%u acquired/released, %u wrong, "
	       "heap %u -> %u bytes, %u -> %u blocks\n",
	       s_spy[0].acquired, s_spy[0].released, s_spy[1].acquired, s_spy[1].released, s_wrong,
	       (unsigned int)(warm.total_size - warm.free_size),
	       (unsigned int)(after.total_size - after.free_size), (unsigned int)warm.used_cnt,
	       (unsigned int)after.used_cnt);
	CHECK(s_spy[0].acquired > 0 && s_spy[1].acquired > 0);
	CHECK_EQ(s_spy[0].acquired, s_spy[0].released);
	CHECK_EQ(s_spy[1].acquired, s_spy[1].released);
	CHECK_EQ(after.total_size - after.free_size, warm.total_size - warm.free_size);
	CHECK_EQ(after.used_cnt, warm.used_cnt);
	lv_obj_delete(l);
}

/* A view's line box takes the largest ascent and descent of its faces, not the first face's. */
static void check_envelope(const lv_font_t *env)
{
	struct gui_font_stats before, after;
	struct font_face *faces[2];
	const lv_font_t *f0, *f1;
	int32_t ascent, base;

	gui_font_stats(&before);
	faces[0] = font_face_get(CAT_INST_400, 24);
	faces[1] = font_face_get(CAT_NOTO_400, 24);
	CHECK(faces[0] && faces[1]);
	if (!faces[0] || !faces[1])
		goto out;
	f0 = font_face_font(faces[0]);
	f1 = font_face_font(faces[1]);
	/* The page's live faces, not new ones */
	CHECK(f0 == font_view_face(env, 0) && f1 == font_view_face(env, 1));
	ascent = MAX(f0->line_height - f0->base_line, f1->line_height - f1->base_line);
	base = MAX(f0->base_line, f1->base_line);
	printf("envelope: Instrument %d/%d, Noto %d/%d, view %d/%d\n", (int)f0->line_height,
	       (int)f0->base_line, (int)f1->line_height, (int)f1->base_line, (int)env->line_height,
	       (int)env->base_line);
	CHECK_EQ(env->base_line, base);
	CHECK_EQ(env->line_height, ascent + base);
	CHECK(env->line_height >= f0->line_height && env->line_height >= f1->line_height);
	CHECK(env->fallback == NULL);
	/*
	 * The two files tell the envelope from the first face's line box. By TinyTTF's metrics
	 * (gen_font_family.py's line_metrics(), from hhea) at 24 px Instrument Sans (970/-250 of
	 * 1000 units) is 29 high with its baseline 6 up and Noto Sans SC (1160/-288) 34 and 6: the
	 * envelope is 34 and 6, face 0's line box 29 and 6.
	 */
	CHECK(env->line_height != f0->line_height || env->base_line != f0->base_line);
out:
	font_face_put(faces[0]);
	font_face_put(faces[1]);
	/* The page's view still holds both faces: these references go, the faces stay */
	gui_font_stats(&after);
	CHECK_EQ(after.destroyed, before.destroyed);
	CHECK_EQ(after.faces_live, before.faces_live);
	CHECK_EQ(after.views, before.views);
}

/* A code point no face has is counted once and logged by the view, not by TinyTTF. */
static void check_missing(lv_obj_t *page)
{
	struct gui_font_stats before, st;
	lv_obj_t *l = lv_obj_find_by_name(page, "han");
	lv_font_glyph_dsc_t g;

	gui_font_stats(&before);
	loader_capture_begin();
	lv_label_set_text(l, "\xF0\x9F\x98\x80");
	lv_refr_now(NULL);
	lv_obj_invalidate(l);
	lv_refr_now(NULL);
	CHECK(!lv_font_get_glyph_dsc(font_of(page, "han"), &g, 0x1F600, 0));
	CHECK_EQ(loader_capture_end(), 0);
	gui_font_stats(&st);
	CHECK_EQ(st.missing, before.missing + 1);
}

static void check_views(lv_obj_t *scr)
{
	struct gui_font_stats before, st;
	const lv_font_t *view;
	lv_obj_t *page;

	gui_font_stats(&before);
	CHECK_EQ(test_component("t_mixed", PAGE_MIX), 0);
	page = loader_create(scr, "t_mixed");
	CHECK(page != NULL);
	if (!page)
		return;
	view = font_of(page, "mixed");
	CHECK(view == font_of(page, "han"));
	CHECK_EQ(font_view_faces(view), 2);
	gui_font_stats(&st);
	/* t_mixed (instrument-sans w400 @ 24 -> [Instrument w400, Noto w400]) is 1 view of 2
	 * faces, and in en the root's default body has the same key so
	 * font_view_get() shares this 1 view. */
	CHECK_EQ(st.views, before.views + 1);
	CHECK_EQ(st.faces_live, before.faces_live + 2);
	/* Every draw of the view from here goes through the spy, which hands TinyTTF nothing
	 * but its own face */
	s_wrong = 0;
	spy(view, true);
	check_pixels(scr, view);
	check_forwarding(scr, view);
	check_envelope(view);
	gui_font_stats(&st);
	CHECK_EQ(st.missing, before.missing);
	check_missing(page);
	lv_obj_delete(page);
	spy(view, false);
	CHECK_EQ(s_wrong, 0);
	loader_component_drop("t_mixed");
	/* A cache entry still acquired would make LVGL warn as the face's caches go */
	loader_capture_begin();
	font_trim();
	CHECK_EQ(loader_capture_end(), 0);
}

/* ---------------------------------------------------------------- idle faces */

/* Unused faces beyond the limit go, the one unused longest first */
static void check_idle_limit(void)
{
	struct font_face *f[CONFIG_JANUS_FONT_IDLE_FACES + 2];
	struct gui_font_stats before, st;
	struct font_face *again;

	font_trim();
	gui_font_stats(&before);
	for (size_t i = 0; i < ARRAY_SIZE(f); i++) {
		f[i] = font_face_get(INSTRUMENT, 11 + i);
		CHECK(f[i] != NULL);
	}
	for (size_t i = 0; i < ARRAY_SIZE(f); i++)
		font_face_put(f[i]);
	gui_font_stats(&st);
	CHECK_EQ(st.faces_idle, CONFIG_JANUS_FONT_IDLE_FACES);
	CHECK_EQ(st.evicted, before.evicted + 2);
	CHECK_EQ(st.created, before.created + ARRAY_SIZE(f));
	/* The newest is kept, the oldest made again */
	again = font_face_get(INSTRUMENT, 11 + ARRAY_SIZE(f) - 1);
	gui_font_stats(&st);
	CHECK_EQ(st.created, before.created + ARRAY_SIZE(f));
	font_face_put(again);
	again = font_face_get(INSTRUMENT, 11);
	gui_font_stats(&st);
	CHECK_EQ(st.created, before.created + ARRAY_SIZE(f) + 1);
	font_face_put(again);
}

/* A new resource revision: idle faces of the old one go at the gui's next turn */
static void check_revision(void)
{
	struct gui_font_stats before, st;

	gui_font_stats(&before);
	CHECK(before.faces_idle > 0);
	resource_changed();
	gui_step();
	gui_font_stats(&st);
	CHECK_EQ(st.faces_idle, 0);
	CHECK_EQ(st.destroyed, before.destroyed + before.faces_idle);
	CHECK_EQ(st.evicted, before.evicted);
}

/* ---------------------------------------------------------------- promoted faces */

/* Drive T: reads /sys directly through Zephyr: a reference font with no staging at all */
static void *direct_open(lv_fs_drv_t *drv, const char *path, lv_fs_mode_t mode)
{
	struct fs_file_t *f = lv_malloc(sizeof(*f));

	LV_UNUSED(drv);
	if (!f || mode != LV_FS_MODE_RD)
		goto fail;
	fs_file_t_init(f);
	if (!fs_open(f, path, FS_O_READ))
		return f;
fail:
	lv_free(f);
	return NULL;
}

static lv_fs_res_t direct_close(lv_fs_drv_t *drv, void *file)
{
	LV_UNUSED(drv);
	fs_close(file);
	lv_free(file);
	return LV_FS_RES_OK;
}

static lv_fs_res_t direct_read(lv_fs_drv_t *drv, void *file, void *buf, uint32_t n, uint32_t *br)
{
	ssize_t got = fs_read(file, buf, n);

	LV_UNUSED(drv);
	*br = got > 0 ? (uint32_t)got : 0;
	return got < 0 ? LV_FS_RES_HW_ERR : LV_FS_RES_OK;
}

static lv_fs_res_t direct_seek(lv_fs_drv_t *drv, void *file, uint32_t pos, lv_fs_whence_t whence)
{
	static const int origin[] = { [LV_FS_SEEK_SET] = FS_SEEK_SET,
				      [LV_FS_SEEK_CUR] = FS_SEEK_CUR,
				      [LV_FS_SEEK_END] = FS_SEEK_END };

	LV_UNUSED(drv);
	return fs_seek(file, pos, origin[whence]) ? LV_FS_RES_HW_ERR : LV_FS_RES_OK;
}

static lv_fs_res_t direct_tell(lv_fs_drv_t *drv, void *file, uint32_t *pos)
{
	LV_UNUSED(drv);
	*pos = (uint32_t)fs_tell(file);
	return LV_FS_RES_OK;
}

static void direct_register(void)
{
	static lv_fs_drv_t drv;

	if (drv.letter)
		return;
	lv_fs_drv_init(&drv);
	drv.letter = 'T';
	drv.open_cb = direct_open;
	drv.close_cb = direct_close;
	drv.read_cb = direct_read;
	drv.seek_cb = direct_seek;
	drv.tell_cb = direct_tell;
	lv_fs_drv_register(&drv);
}

/* Turn the gui until every face of the view can draw text */
static bool view_ready(const lv_font_t *view, const char *text)
{
	for (unsigned i = 0; i < 1000; i++) {
		if (loader_text_ready(view, text))
			return true;
		gui_step();
		osal_sleep_ms(2);
	}
	return false;
}

/*
 * A face opened directly moves to staging when Han text needs it. Its private entry pins
 * nothing and no request is left, so every outline, ASCII too, is read on demand. ASCII laid
 * out through the direct handle before the move, then drawn after it like a page label, with
 * nothing probed first, matches a font read straight from the file once the outlines arrive,
 * and no read finds an outline missing.
 */
static void check_promoted(lv_obj_t *scr)
{
	struct gui_preload_stats initial, before, st;
	struct font_face *face;
	const lv_font_t *view, *font;
	lv_font_t *direct;
	lv_obj_t *a, *b, *ra, *rb;

	direct_register();
	font_trim();
	CHECK(settle(SIZE_MAX));
	gui_preload_stats(&initial);
	face = font_face_get(NOTO, 24);
	view = face ? font_view_get(&face, 1) : NULL;
	font_face_put(face);
	CHECK(view != NULL);
	if (!view)
		return;
	font = font_view_face(view, 0);
	/* No request stages the file: TinyTTF reads it through a direct handle */
	CHECK(gui_sys_font_stream(font) == NULL);
	a = label(scr, view, ASCII);
	lv_obj_update_layout(a);
	/* Snapshot before promotion: view_ready()'s gui_step() may hit LVGL's periodic display
	 * refresh and draw a before lv_refr_now() runs. HAN is 2 outlines, ASCII is 10 more. */
	gui_preload_stats(&before);
	CHECK(view_ready(view, HAN));
	CHECK(gui_sys_font_stream(font) != NULL);
	CHECK(settle(SIZE_MAX));
	gui_preload_stats(&st);
	CHECK_EQ(st.live, initial.live);
	b = label(scr, view, ASCII " " HAN);
	/* The first draw asks for any outlines not yet staged; the gui draws again as they
	 * arrive */
	lv_refr_now(NULL);
	for (unsigned i = 0; i < 200; i++) {
		gui_step();
		osal_sleep_ms(2);
	}
	CHECK(view_ready(view, ASCII " " HAN));
	gui_step();
	direct = lv_tiny_ttf_create_file(NOTO_DIRECT, 24);
	CHECK(direct != NULL);
	if (direct) {
		ra = label(scr, direct, ASCII);
		rb = label(scr, direct, ASCII " " HAN);
		CHECK(same_pixels(a, ra));
		CHECK(same_pixels(b, rb));
		lv_obj_delete(ra);
		lv_obj_delete(rb);
		lv_tiny_ttf_destroy(direct);
	}
	gui_preload_stats(&st);
	printf("promoted: %u unstaged reads, %u outline reads\n", st.fallback - before.fallback,
	       st.glyph_reads - before.glyph_reads);
	CHECK_EQ(st.fallback, before.fallback);
	/* More than HAN's 2 outlines: ASCII outlines were read on demand too. */
	CHECK(st.glyph_reads > before.glyph_reads + 2);
	lv_obj_delete(a);
	lv_obj_delete(b);
	font_view_put(view);
	font_trim();
}

/* A TinyTTF font created without the manager cannot wait for an outline: once its request is
 * gone, a read of one that is not staged is counted, and sysfs logs it once. */
static void check_raw_reader(void)
{
	struct gui_preload_stats before, st;
	lv_font_glyph_dsc_t g;
	lv_font_t *raw;
	int owner = 0;

	CHECK_EQ(wait_ready(&owner, PAGE_A), GUI_READY);
	raw = lv_tiny_ttf_create_file(CAT_NOTO_500, 21);
	gui_preload_release(&owner);
	CHECK(settle(SIZE_MAX));
	CHECK(raw != NULL);
	if (!raw)
		return;
	gui_preload_stats(&before);
	lv_font_get_glyph_dsc(raw, &g, 0x9F99, 0);
	lv_font_get_glyph_dsc(raw, &g, 0x9F9F, 0);
	gui_preload_stats(&st);
	printf("raw reader: %u unstaged reads\n", st.fallback - before.fallback);
	CHECK(st.fallback > before.fallback);
	lv_tiny_ttf_destroy(raw);
}

#ifdef CONFIG_JANUS_PRELOAD_LEDGER
/* ---------------------------------------------------------------- staging budget */

#define BUDGET	      (CONFIG_JANUS_PRELOAD_KB * 1024u)
#define PAGE_IDLE     "S:test/xml/fonts_budget_idle.xml"
#define PAGE_BUDGET   "S:test/xml/fonts_budget_page.xml"
#define PAGE_MANY     "S:test/xml/fonts_budget_many.xml"
#define BALLAST_LARGE "S:fonts/noto-sans-sc/NotoSansSC-w500-gb2312.ttf"
#define BALLAST_SMALL "S:fonts/test/InstrumentSans-w400.ttf"
#define BUDGET_ERROR  "staging budget exceeded"

static int s_ballast[GUI_PRELOAD_LEDGER_MAX_SLOTS];
static unsigned s_ballasts;
static unsigned s_reclaims;

static bool claim_released(void)
{
	s_reclaims++;
	return true;
}

static size_t staged(void)
{
	struct gui_preload_stats st;

	gui_preload_stats(&st);
	return st.used;
}

/* Hold staged copies of whole files, which nothing can reclaim, until less than need is
 * left: a request's own font file is private, so each copy costs its full size. */
static void fill(size_t need)
{
	const char *const kinds[] = { BALLAST_LARGE, BALLAST_SMALL };

	for (unsigned k = 0; k < ARRAY_SIZE(kinds); k++) {
		size_t cost = 0;

		while (s_ballasts < ARRAY_SIZE(s_ballast) && BUDGET - staged() >= need) {
			size_t used = staged();

			/* A large copy only while it still leaves room for the page */
			if (!k && cost && BUDGET - used < need + cost)
				break;
			CHECK_EQ(wait_ready(&s_ballast[s_ballasts], kinds[k]), GUI_READY);
			s_ballasts++;
			cost = staged() - used;
		}
	}
	printf("  ballast: %u requests, %u of %u bytes staged, %u needed\n", s_ballasts,
	       (unsigned int)staged(), BUDGET, (unsigned int)need);
	CHECK(BUDGET - staged() < need);
}

static void empty(size_t used)
{
	while (s_ballasts)
		gui_preload_release(&s_ballast[--s_ballasts]);
	CHECK(settle_bare(used));
}

/* Poll a request to its end, at most 1000 times */
static enum gui_load poll(const void *owner, const char *path)
{
	enum gui_load r = GUI_LOADING;

	for (unsigned i = 0; i < 1000 && r == GUI_LOADING; i++) {
		r = gui_preload(owner, path);
		if (r == GUI_LOADING)
			osal_sleep_ms(2);
	}
	return r;
}

/*
 * Idle faces give their staging back when a page would not fit otherwise: the page fails for
 * lack of budget, the idle faces are trimmed and the page is submitted once more. Without idle
 * faces the failure stands, with the budget diagnostic. A reclaim that frees nothing useful
 * still gets exactly one more try. A missing file is no budget failure.
 */
static void check_budget(lv_obj_t *scr)
{
	struct gui_preload_stats st, before;
	struct gui_font_stats fs, fs_before;
	stage_reclaim_fn manager;
	size_t base, need, idle, filled;
	enum gui_load r;
	lv_obj_t *page;
	int owner = 0;

	font_trim();
	CHECK(settle(SIZE_MAX));
	base = staged();
	CHECK_EQ(wait_ready(&owner, PAGE_BUDGET), GUI_READY);
	need = staged() - base;
	gui_preload_release(&owner);
	CHECK(settle_bare(base));

	/* Idle faces holding two distinct weights of Noto Sans SC (w500: 2,230,016 B, prefix
	 * 91,669 B; w600: 2,229,368 B, prefix 91,669 B) plus their paired Instrument Sans files
	 * (w550: 37,072 B; w600: 37,116 B) at 20 px -> 4 faces, all disjoint from PAGE_BUDGET's
	 * w400 pair. */
	CHECK_EQ(test_component("t_budget_idle", PAGE_IDLE), 0);
	page = loader_create(scr, "t_budget_idle");
	CHECK(page != NULL);
	if (page)
		lv_obj_delete(page);
	loader_component_drop("t_budget_idle");
	CHECK(settle(SIZE_MAX));
	idle = staged() - base;
	gui_font_stats(&fs_before);
	/* 2 <Font> lists (w500, w600 at 20 px) x 2 files each = 4 idle faces. */
	CHECK_EQ(fs_before.faces_idle, 4);
	printf("budget: page needs %u bytes, idle faces hold %u\n", (unsigned int)need,
	       (unsigned int)idle);

	fill(need);
	CHECK(BUDGET - staged() + idle >= need);
	filled = staged();
	gui_preload_stats(&before);
	r = poll(&owner, PAGE_BUDGET);
	gui_preload_stats(&st);
	gui_font_stats(&fs);
	printf("  with idle faces: %s, %u retries, %u submissions, %u evicted\n",
	       r == GUI_READY ? "ready" : "not ready", st.retries - before.retries,
	       st.queued - before.queued, fs.evicted - fs_before.evicted);
	CHECK_EQ(r, GUI_READY);
	CHECK_EQ(st.retries, before.retries + 1);
	CHECK_EQ(st.queued, before.queued + 2);
	/* All 4 idle faces of PAGE_IDLE are evicted before the retry. */
	CHECK_EQ(fs.evicted, fs_before.evicted + 4);
	CHECK_EQ(fs.faces_idle, 0);
	CHECK(settle(filled - idle + need));
	gui_preload_release(&owner);
	empty(base);

	/* No idle faces: the budget failure stands, without another try */
	fill(need);
	gui_preload_stats(&before);
	r = poll(&owner, PAGE_BUDGET);
	gui_preload_stats(&st);
	printf("  without idle faces: %s, %u retries, %u submissions, \"%s\"\n",
	       r == GUI_LOAD_FAILED ? "failed" : "not failed", st.retries - before.retries,
	       st.queued - before.queued,
	       r == GUI_LOAD_FAILED ? gui_preload_error(&owner, NULL) : "");
	CHECK_EQ(r, GUI_LOAD_FAILED);
	CHECK_EQ(st.retries, before.retries);
	CHECK_EQ(st.queued, before.queued + 1);
	CHECK(r == GUI_LOAD_FAILED && !strcmp(gui_preload_error(&owner, NULL), BUDGET_ERROR));
	gui_preload_release(&owner);

	/* A reclaim that claims success but frees nothing: one more try, then the failure */
	manager = stage_set_reclaim(claim_released);
	s_reclaims = 0;
	gui_preload_stats(&before);
	r = poll(&owner, PAGE_BUDGET);
	gui_preload_stats(&st);
	printf("  useless reclaim: %s, %u retries, %u submissions, %u reclaims\n",
	       r == GUI_LOAD_FAILED ? "failed" : "not failed", st.retries - before.retries,
	       st.queued - before.queued, s_reclaims);
	CHECK_EQ(r, GUI_LOAD_FAILED);
	CHECK_EQ(st.retries, before.retries + 1);
	CHECK_EQ(st.queued, before.queued + 2);
	CHECK_EQ(s_reclaims, 1);
	CHECK(r == GUI_LOAD_FAILED && !strcmp(gui_preload_error(&owner, NULL), BUDGET_ERROR));
	gui_preload_release(&owner);
	empty(base);

	/* A missing file is not a budget failure: no reclaim, no retry */
	s_reclaims = 0;
	gui_preload_stats(&before);
	r = poll(&owner, "S:test/xml/missing.xml");
	gui_preload_stats(&st);
	CHECK_EQ(r, GUI_LOAD_FAILED);
	CHECK_EQ(s_reclaims, 0);
	CHECK_EQ(st.retries, before.retries);
	CHECK(r == GUI_LOAD_FAILED && strcmp(gui_preload_error(&owner, NULL), BUDGET_ERROR));
	gui_preload_release(&owner);
	stage_set_reclaim(manager);
	CHECK(settle_bare(base));
}

/* Wait for the worker, without a poll that would submit anything again */
static void worker_done(void)
{
	for (unsigned i = 0; i < 1000 && !gui_preload_settled(); i++)
		osal_sleep_ms(2);
	CHECK(gui_preload_settled());
}

/*
 * A page that does not fit beside another one holds nothing meanwhile, and loads once that has
 * gone. Nothing else has to go for it.
 */
static void check_budget_waits(void)
{
	int first = 0, second = 0, third = 0;
	struct gui_preload_stats st, before;
	stage_reclaim_fn manager;
	enum gui_load r = GUI_LOAD_FAILED;
	size_t base, room = 0;

	font_trim();
	CHECK(settle(SIZE_MAX));
	base = staged();
	CHECK_EQ(wait_ready(&first, PAGE_MANY), GUI_READY);
	manager = stage_set_reclaim(NULL);
	/* What a second one takes to load beside it */
	while (r != GUI_READY && room < BUDGET) {
		room += 1024;
		CHECK(gui_preload_hold(room));
		r = poll(&second, PAGE_MANY);
		gui_preload_release(&second);
		worker_done();
	}
	CHECK_EQ(r, GUI_READY);
	printf("budget: a second page takes %u bytes to load\n", (unsigned int)room);

	stage_set_reclaim(claim_released);
	s_reclaims = 0;
	gui_preload_stats(&before);
	CHECK_EQ(gui_preload(&second, PAGE_MANY), GUI_LOADING);
	CHECK_EQ(gui_preload(&third, PAGE_MANY), GUI_LOADING);
	worker_done();
	CHECK_EQ(poll(&second, PAGE_MANY), GUI_READY);
	gui_preload_release(&second);
	worker_done();
	CHECK_EQ(poll(&third, PAGE_MANY), GUI_READY);
	gui_preload_stats(&st);
	CHECK_EQ(st.retries, before.retries + 1);
	CHECK_EQ(st.queued, before.queued + 3);
	CHECK_EQ(st.failures, before.failures);
	CHECK_EQ(s_reclaims, 0);
	stage_set_reclaim(manager);
	gui_preload_release(&third);
	gui_preload_release(&first);
	worker_done();
	CHECK(gui_preload_hold(BUDGET));
	font_trim();
	CHECK(settle(base));
}
#endif

void test_fonts(void)
{
	lv_obj_t *scr = lv_screen_active();
	struct gui_font_stats base;
	struct gui_preload_stats initial;

	s_close.runner = k_current_get();
	font_trim();
	CHECK(settle(SIZE_MAX));
	gui_preload_stats(&initial);
	/* Views first: no view has been drawn before, so a wrong forward is caught by the spy */
	check_views(scr);
	CHECK(settle_bare(initial.used));
	gui_font_stats(&base);
	CHECK_EQ(base.faces_idle, 0);
	check_sharing(scr, &base);
	check_shared_lifetime(&base);
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	check_idle_staging();
#endif
	check_evict(&initial);
	check_idle_limit();
	check_revision();
	check_promoted(scr);
	check_raw_reader();
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	check_budget(scr);
	check_budget_waits();
#endif
	font_trim();
}
