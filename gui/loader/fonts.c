// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Share one TinyTTF instance per file, revision and size across pages, cache pair metrics in
 * front of it, and give labels views that look glyphs up in an ordered list of faces.
 */
#include "loader/fonts.h"
#include "loader/loader.h"
#include "gui/gui.h"
#include "gui/preload.h"
#include "compositor/still.h"
#include "resources/path.h"
#include "text/text.h"
#include "text/unicode.h"
#include "zephyr/preload.h"
#include "zephyr/sysfs.h"

#include "osal/log.h"

#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

/* The answering face's index in a view, above the TrueType glyph id. */
#define FACE_SHIFT 24
#define GLYPH_MASK ((1u << FACE_SHIFT) - 1)
/* Missing code points a view logs, once each, and placeholders it counts once each. */
#define MISSING_LOGGED 8
/* What an emoji no face draws shows as: WHITE SQUARE */
#define EMOJI_BOX 0x25A1u

/*
 * A face caches the full metrics for a pair of Unicode codepoints. Without this cache each
 * layout and redraw does another character and kerning lookup in the file. Keep the separate
 * TinyTTF kerning cache disabled because the metrics here already include the kerning
 * adjustment.
 *
 * The cache has LOADER_GLYPH_SETS sets of LOADER_GLYPH_WAYS pairs each; a pair goes into the set
 * loader_glyph_set() picks, in place of the pair of that set used longest ago. With one pair per
 * slot, two pairs of one label that met in a slot ("ma" and "l" at the end of "Minimal") threw
 * each other out on every draw, as LVGL asks for each glyph several times a draw, and each time
 * the font file was read again: 8 ms a frame on mps2. Now a set takes that many pairs before
 * any goes. All of them hold what a page writes in one face: a page of Settings some 120 pairs,
 * its pickers of a date and a time over 200. A cache for fewer throws out the first pairs of a
 * page before it comes to the last, so that each layout of the page reads the file for all.
 *
 * An entry has of the glyph what TinyTTF tells, without the pointers it always leaves the same.
 */
struct glyph_entry {
	uint32_t letter : 21, found : 1, placeholder : 1;
	uint32_t next : 21, format : 8;
	/* When it was last asked for, of the cache's clock; 0 while the entry is unused */
	uint32_t used;
	uint32_t glyph;
	uint16_t adv_w, box_w, box_h, stride;
	int16_t ofs_x, ofs_y;
};

struct glyph_cache {
	/* The backing's staged lease, NULL while TinyTTF reads a direct handle */
	struct staged_file *stream;
	uint32_t epoch;
	/* Counts lookups, from 1 */
	uint32_t clock;
	uint32_t misses;
	struct glyph_entry e[LOADER_GLYPH_SETS][LOADER_GLYPH_WAYS];
};

/* Owned by the manager. refs counts views and pages; at 0 the face is idle and idle holds
 * the stamp of when it became so. */
struct font_face {
	struct font_face *next;
	lv_font_t *font;
	unsigned refs, revision;
	int32_t size;
	uint32_t idle;
	struct glyph_cache cache;
	char path[];
};

/* font is what labels hold; its dsc and user_data point back here. */
struct font_view {
	lv_font_t font;
	struct font_view *next;
	unsigned refs, count;
	unsigned missing_count, box_count;
	uint32_t missing[MISSING_LOGGED];
	uint32_t boxes[MISSING_LOGGED];
	struct font_face *faces[];
};

enum lookup {
	ABSENT,
	FOUND,
	/* The outline is not staged yet, or the font is moving to staging: ask again later */
	PENDING,
};

static struct font_face *faces;
static struct font_view *views;
static struct {
	unsigned live, idle, views, revision;
	uint32_t created, destroyed, evicted, missing, placeholders, stamp;
	/* Idle faces are offered to staging as reclaimable once the first face exists */
	bool registered;
} s;
static bool refresh_fonts;

/*
 * Both characters mixed by multiplying with odd constants (from the golden ratio and MurmurHash3)
 * and taking the top bits, which every bit of both reaches: neighbouring characters, as in a
 * word, spread over the sets rather than stepping through them
 */
unsigned int loader_glyph_set(uint32_t letter, uint32_t next)
{
	uint32_t h = letter * 0x9e3779b1u ^ next * 0x85ebca6bu;

	h ^= h >> 15;
	h *= 0x2c1b3c6du;
	return (h >> 24) % LOADER_GLYPH_SETS;
}

static void forget_pairs(struct glyph_cache *c)
{
	memset(c->e, 0, sizeof(c->e));
	c->epoch = c->stream ? stage_epoch(c->stream) : 0;
}

/*
 * A face reading its file through a direct handle asks whether it has moved to staging, and
 * with request also asks to move it. Once it has, the pairs cached so far came through the
 * handle and say nothing about which outlines are staged: the promoted private entry pins
 * none. Forget them, so every glyph, ASCII too, is probed before TinyTTF reads it again.
 * Every caller that adopts the staged entry goes through here.
 */
static int adopt(struct font_face *face, bool request)
{
	struct glyph_cache *c = &face->cache;
	int rc = gui_sys_prepare_font(face->font, &c->stream, request);

	if (c->stream)
		forget_pairs(c);
	return rc;
}

/*
 * Whether TinyTTF can read what a code point needs now. Control characters it answers without
 * the file. Through a direct handle it reads the file itself, so ASCII is always there and other
 * text first moves the font to staging. A staged font has an outline only while a set of its
 * outlines or the recent list does: probe every code point there.
 */
static int probe(struct font_face *face, uint32_t cp)
{
	struct glyph_cache *c = &face->cache;

	if (cp < 0x20)
		return GUI_READY;
	if (!c->stream) {
		int rc;

		if (cp < 128)
			return GUI_READY;
		rc = adopt(face, true);
		if (rc != GUI_READY)
			return rc;
	}
	return stage_glyph(c->stream, cp);
}

/* TinyTTF's own lookup. A face ahead of another in a view may lack a glyph: that is no error. */
static bool tiny_glyph(struct font_face *face, lv_font_glyph_dsc_t *dsc, uint32_t letter,
		       uint32_t next, bool quiet)
{
	bool found;

	if (quiet)
		loader_log_quiet(true);
	found = face->font->get_glyph_dsc(face->font, dsc, letter, next);
	if (quiet)
		loader_log_quiet(false);
	return found;
}

static enum lookup answer(const struct glyph_entry *e, lv_font_glyph_dsc_t *dsc)
{
	*dsc = (lv_font_glyph_dsc_t){
		.gid.index = e->glyph,
		.format = (lv_font_glyph_format_t)e->format,
		.adv_w = e->adv_w,
		.box_w = e->box_w,
		.box_h = e->box_h,
		.ofs_x = e->ofs_x,
		.ofs_y = e->ofs_y,
		.stride = e->stride,
		.is_placeholder = e->placeholder,
	};
	return e->found ? FOUND : ABSENT;
}

/* One face's answer for letter followed by next, through its pair cache */
static enum lookup face_glyph(struct font_face *face, lv_font_glyph_dsc_t *dsc, uint32_t letter,
			      uint32_t next, bool quiet)
{
	struct glyph_cache *c = &face->cache;
	struct glyph_entry *set = c->e[loader_glyph_set(letter, next)];
	struct glyph_entry *old = &set[0];
	bool found;
	int a, b;

	if (!c->stream && adopt(face, false) == GUI_LOADING) {
		refresh_fonts = true;
		return PENDING;
	}
	if (c->stream && c->epoch != stage_epoch(c->stream))
		forget_pairs(c);
	/*
	 * Some thousand lookups a frame wrap the clock in hours; after that the oldest stamps would
	 * look the newest, so the cache starts empty again instead
	 */
	if (++c->clock == 0) {
		memset(c->e, 0, sizeof(c->e));
		c->clock = 1;
	}
	for (size_t i = 0; i < LOADER_GLYPH_WAYS; i++) {
		struct glyph_entry *e = &set[i];

		if (e->used && e->letter == letter && e->next == next) {
			e->used = c->clock;
			return answer(e, dsc);
		}
		if (e->used < old->used)
			old = e;
	}
	/* The descriptor and bitmap paths both touch glyf. Kerning may also
	 * ask TinyTTF to create the next letter's descriptor. Never cache a
	 * temporary miss. Bound labels defer their whole update before this
	 * point. Other LVGL users are refreshed when the worker finishes. */
	a = probe(face, letter);
	b = probe(face, next);
	if (a <= 0 || b <= 0) {
		if (!a || !b)
			refresh_fonts = true;
		if (a <= 0)
			return PENDING;
		return tiny_glyph(face, dsc, letter, 0, quiet) ? FOUND : ABSENT;
	}

	c->misses++;
	/* Without the glyph dsc may stay as it is */
	memset(dsc, 0, sizeof(*dsc));
	found = tiny_glyph(face, dsc, letter, next, quiet);
	*old = (struct glyph_entry){
		.letter = letter,
		.next = next,
		.found = found,
		.placeholder = dsc->is_placeholder,
		.format = dsc->format,
		.used = c->clock,
		.glyph = dsc->gid.index,
		.adv_w = dsc->adv_w,
		.box_w = dsc->box_w,
		.box_h = dsc->box_h,
		.stride = dsc->stride,
		.ofs_x = dsc->ofs_x,
		.ofs_y = dsc->ofs_y,
	};
	return answer(old, dsc);
}

static bool tag(lv_font_glyph_dsc_t *dsc, unsigned index)
{
	dsc->gid.index = (dsc->gid.index & GLYPH_MASK) | (uint32_t)index << FACE_SHIFT;
	return true;
}

static void missing(struct font_view *v, uint32_t cp)
{
	for (unsigned i = 0; i < v->missing_count; i++)
		if (v->missing[i] == cp)
			return;
	s.missing++;
	if (v->missing_count == MISSING_LOGGED)
		return;
	v->missing[v->missing_count++] = cp;
	LOG_WRN("font: U+%04X is in no face of %s at %d px%s", (unsigned int)cp, v->faces[0]->path,
		(int)v->faces[0]->size, v->count > 1 ? " or its fallbacks" : "");
}

/*
 * An emoji's private code point that no face of the view has (unicode.h) is drawn as the
 * view's U+25A1, from the first face that has it, with no kerning, and counted as a
 * placeholder, once for each of the first eight a view draws and on every lookup after that,
 * as missing() counts. A view whose faces lack U+25A1 too counts the emoji as missing. This is
 * where color emoji attach later: a face that answers the private code points itself, such as
 * an image face for the script Zsye in a view's ordered list, is asked first like any other,
 * and only when none does is the box drawn. The return is view_glyph_dsc()'s.
 */
static enum lookup box(struct font_view *v, lv_font_glyph_dsc_t *dsc, uint32_t letter)
{
	bool pending = false;

	for (unsigned i = 0; i < v->count; i++) {
		switch (face_glyph(v->faces[i], dsc, EMOJI_BOX, 0, true)) {
		case FOUND:
			if (dsc->is_placeholder)
				break;
			tag(dsc, i);
			for (unsigned k = 0; k < v->box_count; k++)
				if (v->boxes[k] == letter)
					return FOUND;
			s.placeholders++;
			if (v->box_count < MISSING_LOGGED)
				v->boxes[v->box_count++] = letter;
			return FOUND;
		case PENDING:
			pending = true;
			break;
		default:
			break;
		}
	}
	return pending ? PENDING : ABSENT;
}

/*
 * The first face that has the letter answers, with letter_next for its kerning: a next letter
 * that face lacks kerns as 0, as in LVGL's fallback chain. A face whose outline is still being
 * staged is skipped this time and the labels are refreshed when it arrives. LVGL sets
 * resolved_font to the view afterwards; the face's index goes into gid.index for the bitmap.
 */
static bool view_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter,
			   uint32_t next)
{
	struct font_view *v = font->user_data;
	unsigned placeholder = v->count;
	bool pending = false;

	for (unsigned i = 0; i < v->count; i++) {
		switch (face_glyph(v->faces[i], dsc, letter, next, i + 1 < v->count)) {
		case FOUND:
			if (!dsc->is_placeholder)
				return tag(dsc, i);
			if (placeholder == v->count)
				placeholder = i;
			break;
		case PENDING:
			pending = true;
			break;
		default:
			break;
		}
	}
	if (placeholder < v->count) {
		face_glyph(v->faces[placeholder], dsc, letter, next, true);
		return tag(dsc, placeholder);
	}
	if (!pending && emoji_is_private(letter)) {
		switch (box(v, dsc, letter)) {
		case FOUND:
			return true;
		case PENDING:
			return false;
		default:
			break;
		}
	}
	if (!pending)
		missing(v, letter);
	return false;
}

/*
 * TinyTTF's bitmap and release callbacks read resolved_font->dsc and gid.index. Hand them the
 * face and the plain glyph id for the call, then put back what LVGL's descriptor said.
 */
static const lv_font_t *enter(lv_font_glyph_dsc_t *g, uint32_t *tagged)
{
	const struct font_view *v = g->resolved_font->user_data;
	unsigned index = g->gid.index >> FACE_SHIFT;

	if (index >= v->count)
		return NULL;
	*tagged = g->gid.index;
	g->gid.index &= GLYPH_MASK;
	g->resolved_font = v->faces[index]->font;
	return g->resolved_font;
}

static const void *view_glyph_bitmap(lv_font_glyph_dsc_t *g, lv_draw_buf_t *draw_buf)
{
	const lv_font_t *view = g->resolved_font;
	const lv_font_t *face;
	const void *bitmap;
	uint32_t tagged;

	face = enter(g, &tagged);
	if (!face)
		return NULL;
	bitmap = face->get_glyph_bitmap(g, draw_buf);
	g->resolved_font = view;
	g->gid.index = tagged;
	return bitmap;
}

static void view_release_glyph(const lv_font_t *font, lv_font_glyph_dsc_t *g)
{
	const lv_font_t *face;
	uint32_t tagged;

	if (!g || g->resolved_font != font)
		return;
	face = enter(g, &tagged);
	if (face && face->release_glyph)
		face->release_glyph(face, g);
	g->resolved_font = font;
	if (face)
		g->gid.index = tagged;
}

static bool is_view(const lv_font_t *font)
{
	return font && font->get_glyph_dsc == view_glyph_dsc;
}

static void ref(struct font_face *f)
{
	if (!f->refs++) {
		s.idle--;
		s.live++;
	}
}

static void destroy(struct font_face *f, bool evicted)
{
	lv_tiny_ttf_destroy(f->font);
	lv_free(f);
	s.idle--;
	s.destroyed++;
	if (evicted)
		s.evicted++;
}

/* Destroy idle faces of an older revision, or every idle face, then the least recently used
 * beyond the limit. */
static void sweep(bool all)
{
	unsigned revision = resource_revision();
	struct font_face **link = &faces, **oldest, *f;

	s.revision = revision;
	while (*link) {
		f = *link;
		if (!f->refs && (all || f->revision != revision)) {
			*link = f->next;
			destroy(f, all);
		} else {
			link = &f->next;
		}
	}
	while (s.idle > CONFIG_JANUS_FONT_IDLE_FACES) {
		oldest = NULL;
		for (link = &faces; *link; link = &(*link)->next)
			if (!(*link)->refs && (!oldest || (*link)->idle < (*oldest)->idle))
				oldest = link;
		if (!oldest)
			break;
		f = *oldest;
		*oldest = f->next;
		destroy(f, true);
	}
}

/* Staging is full for a request: idle faces and the outline sets that nobody uses give back
 * their staged files, which the worker frees before the request is tried again. */
static bool release_idle(void)
{
	bool faces = s.idle;

	sweep(true);
	return stage_trim() || faces;
}

void font_collect(void)
{
	if (s.revision != resource_revision())
		sweep(false);
}

void font_trim(void)
{
	sweep(true);
	stage_trim();
}

struct font_face *font_face_get(const char *path, int32_t size)
{
	unsigned revision = resource_revision();
	struct font_face *f;
	uint32_t glyphs;

	if (size <= 0)
		return NULL;
	if (!s.registered) {
		s.registered = true;
		stage_set_reclaim(release_idle);
	}
	font_collect();
	for (f = faces; f; f = f->next)
		if (f->revision == revision && f->size == size && !strcmp(f->path, path)) {
			ref(f);
			return f;
		}
	f = lv_malloc_zeroed(sizeof(*f) + strlen(path) + 1);
	if (!f)
		return NULL;
	/* TinyTTF counts its caches in entries. Give each face about the same bytes:
	 * a CJK bitmap at 136 px costs far more than a Latin one at 20 px. */
	glyphs = CONFIG_JANUS_FONT_FACE_CACHE_KB * 1024u / ((uint32_t)size * (uint32_t)size);
	glyphs = LV_CLAMP(16, glyphs, LV_TINY_TTF_CACHE_GLYPH_CNT);
	f->font = gui_sys_create_font(path, size, glyphs);
	if (!f->font) {
		lv_free(f);
		return NULL;
	}
	f->cache.stream = gui_sys_font_stream(f->font);
	f->refs = 1;
	f->revision = revision;
	f->size = size;
	strcpy(f->path, path);
	f->next = faces;
	faces = f;
	s.live++;
	s.created++;
	return f;
}

void font_face_put(struct font_face *f)
{
	if (!f || --f->refs)
		return;
	s.live--;
	s.idle++;
	f->idle = ++s.stamp;
	sweep(false);
}

const lv_font_t *font_face_font(const struct font_face *face)
{
	return face->font;
}

/* The envelope of the faces' line boxes, as fonts.h has it; the rest is the first face's */
static void view_metrics(struct font_view *v)
{
	const lv_font_t *head = v->faces[0]->font;
	lv_font_t *font = &v->font;
	int32_t ascent = 0, base = 0;

	for (unsigned i = 0; i < v->count; i++) {
		const lv_font_t *f = v->faces[i]->font;

		ascent = LV_MAX(ascent, f->line_height - f->base_line);
		base = LV_MAX(base, f->base_line);
	}
	font->line_height = ascent + base;
	font->base_line = base;
	font->cap_height = head->cap_height;
	font->x_height = head->x_height;
	font->subpx = head->subpx;
	font->kerning = head->kerning;
	font->underline_position = head->underline_position;
	font->underline_thickness = head->underline_thickness;
}

const lv_font_t *font_view_get(struct font_face *const *list, unsigned count)
{
	struct font_view *v;

	if (!count || count > FONT_VIEW_FACES)
		return NULL;
	for (v = views; v; v = v->next)
		if (v->count == count && !memcmp(v->faces, list, count * sizeof(*list))) {
			v->refs++;
			return &v->font;
		}
	v = lv_malloc_zeroed(sizeof(*v) + count * sizeof(*list));
	if (!v)
		return NULL;
	v->refs = 1;
	v->count = count;
	for (unsigned i = 0; i < count; i++) {
		v->faces[i] = list[i];
		ref(list[i]);
	}
	view_metrics(v);
	v->font.get_glyph_dsc = view_glyph_dsc;
	v->font.get_glyph_bitmap = view_glyph_bitmap;
	v->font.release_glyph = view_release_glyph;
	v->font.dsc = v;
	v->font.user_data = v;
	v->font.fallback = NULL;
	v->font.static_bitmap = 0;
	v->next = views;
	views = v;
	s.views++;
	return &v->font;
}

void font_view_put(const lv_font_t *font)
{
	struct font_view *v, **link = &views;

	if (!is_view(font))
		return;
	v = font->user_data;
	if (--v->refs)
		return;
	while (*link != v)
		link = &(*link)->next;
	*link = v->next;
	s.views--;
	for (unsigned i = 0; i < v->count; i++)
		font_face_put(v->faces[i]);
	lv_free(v);
}

unsigned font_view_faces(const lv_font_t *font)
{
	return is_view(font) ? ((const struct font_view *)font->user_data)->count : 0;
}

const lv_font_t *font_view_face(const lv_font_t *font, unsigned index)
{
	const struct font_view *v = is_view(font) ? font->user_data : NULL;

	return v && index < v->count ? v->faces[index]->font : NULL;
}

bool loader_text_ready(const lv_font_t *font, const char *text)
{
	const struct font_view *v = is_view(font) ? font->user_data : NULL;
	bool ready = true;

	for (unsigned k = 0; v && k < v->count; k++) {
		bool emoji = false;
		uint32_t i = 0;

		while (text[i]) {
			uint32_t cp = text_next(text, &i);

			if (probe(v->faces[k], cp) == GUI_LOADING)
				ready = false;
			emoji |= emoji_is_private(cp);
		}
		/* The box an emoji may be drawn as */
		if (emoji && probe(v->faces[k], EMOJI_BOX) == GUI_LOADING)
			ready = false;
	}
	return ready;
}

void loader_refresh_fonts(void)
{
	if (refresh_fonts) {
		refresh_fonts = false;
		lv_obj_report_style_change(NULL);
		still_changed_all();
	}
}

uint32_t loader_glyph_misses(const lv_font_t *font)
{
	const struct font_view *v = is_view(font) ? font->user_data : NULL;
	uint32_t misses = 0;

	for (unsigned i = 0; v && i < v->count; i++)
		misses += v->faces[i]->cache.misses;
	return misses;
}

const char *gui_font_file(const lv_font_t *font)
{
	return is_view(font) ? ((const struct font_view *)font->user_data)->faces[0]->path : NULL;
}

void gui_font_stats(struct gui_font_stats *out)
{
	memset(out, 0, sizeof(*out));
	gui_sys_font_stats(out);
	out->faces_live = s.live;
	out->faces_idle = s.idle;
	out->views = s.views;
	out->created = s.created;
	out->destroyed = s.destroyed;
	out->evicted = s.evicted;
	out->missing = s.missing;
	out->placeholders = s.placeholders;
}
