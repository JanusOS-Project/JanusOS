// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Resolve a text style, or a family at a weight and size, into an ordered list of font files.
 */

/* The rules are the design's (docs/architecture/text-fonts.md, "Script fallback" and
 * "Weights"): a language's families from its scripts then the default order, the nearest
 * weight with the lighter file on a tie, and tnum files ahead of the normal list. */
#include "fonts/catalog.h"

#include <string.h>

static bool same(const char *a, const char *b)
{
	return a && b && !strcmp(a, b);
}

static const struct fonts_lang_entry *find_lang(const struct fonts_catalog *c, const char *lang)
{
	for (unsigned int i = 0; i < c->lang_count; i++)
		if (same(lang, fonts_str(c, c->langs[i].code)))
			return &c->langs[i];
	return NULL;
}

static bool has(const uint8_t *list, unsigned int n, uint8_t v)
{
	for (unsigned int i = 0; i < n; i++)
		if (list[i] == v)
			return true;
	return false;
}

/*
 * Append the families of lang to list (n entries already there): those of its lang.scripts in
 * order, then those of the default scripts it did not name. A family already in the list, a
 * script without a family and a Zsym family are passed over; a script of lang.scripts without
 * a family sets its bit in *unmapped. The new length.
 */
static unsigned int lang_families(const struct fonts_catalog *c, const char *lang, uint8_t *list,
				  unsigned int n, uint16_t *unmapped)
{
	const struct fonts_lang_entry *l = find_lang(c, lang);
	unsigned int declared = l ? l->count : 0;
	uint16_t seen = 0;

	for (unsigned int i = 0; i < declared + c->order_count; i++) {
		uint8_t s = i < declared ? l->scripts[i] : c->order[i - declared];
		uint8_t f;

		if (seen & (1u << s))
			continue;
		seen |= (uint16_t)(1u << s);
		f = c->stack[s];
		if (f == FONTS_NONE) {
			if (i < declared)
				*unmapped |= (uint16_t)(1u << s);
			continue;
		}
		if (c->families[f].symbol || has(list, n, f))
			continue;
		list[n++] = f;
	}
	return n;
}

/* The file of family f nearest to weight among its tnum or normal files, the lighter of two
 * equally near; FONTS_NONE when it has no such file */
static uint8_t pick(const struct fonts_catalog *c, uint8_t f, uint16_t weight, bool tnum)
{
	const struct fonts_family_entry *fam = &c->families[f];
	uint8_t best = FONTS_NONE;
	unsigned int best_dist = ~0u;

	for (unsigned int i = fam->first; i < (unsigned int)fam->first + fam->count; i++) {
		const struct fonts_file_entry *x = &c->files[i];
		unsigned int dist;

		if (x->tnum != tnum)
			continue;
		dist = x->weight > weight ? x->weight - weight : weight - x->weight;
		if (dist < best_dist || (dist == best_dist && x->weight < c->files[best].weight)) {
			best = (uint8_t)i;
			best_dist = dist;
		}
	}
	return best;
}

static void apply(struct fonts_values *to, const struct fonts_values *from)
{
	if (from->set & FONTS_SET_WEIGHT)
		to->weight = from->weight;
	if (from->set & FONTS_SET_SIZE)
		to->size = from->size;
	if (from->set & FONTS_SET_LINE)
		to->line_height = from->line_height;
	if (from->set & FONTS_SET_SPACING)
		to->letter_spacing = from->letter_spacing;
	if (from->set & FONTS_SET_TNUM)
		to->tnum = from->tnum;
}

static enum fonts_error failed(const struct fonts_request *q, struct fonts_diagnostic *d,
			       enum fonts_error e)
{
	if (d)
		*d = (struct fonts_diagnostic){ e, q ? q->path : NULL, q ? q->line : 0 };
	return e;
}

/* The files of the families in list for the values, tnum files first; FONTS_LIMIT past
 * FONTS_LIST entries */
static enum fonts_error files(const struct fonts_catalog *c, const uint8_t *list, unsigned int n,
			      const struct fonts_values *v, struct fonts_result *out)
{
	for (unsigned int pass = v->tnum ? 0 : 1; pass < 2; pass++) {
		for (unsigned int i = 0; i < n; i++) {
			uint8_t x = pick(c, list[i], v->weight, pass == 0);

			if (x == FONTS_NONE)
				continue;
			if (out->count >= FONTS_LIST)
				return FONTS_LIMIT;
			out->faces[out->count].path = fonts_str(c, c->files[x].path);
			out->faces[out->count].size = v->size;
			out->count++;
		}
	}
	return out->count ? FONTS_OK : FONTS_MISSING;
}

enum fonts_error fonts_resolve(const struct fonts_catalog *c, const struct fonts_request *q,
			       struct fonts_result *out, struct fonts_diagnostic *d)
{
	struct fonts_values v = { 0 };
	uint8_t list[FONTS_FAMILIES];
	unsigned int n = 0;
	enum fonts_error e;

	if (out)
		memset(out, 0, sizeof(*out));
	if (d)
		*d = (struct fonts_diagnostic){ FONTS_OK, NULL, 0 };
	if (!c || !q || !out)
		return failed(q, d, FONTS_VALUE);
	if (q->style) {
		int s = -1;

		for (unsigned int i = 0; i < c->style_count; i++)
			if (same(q->style, fonts_str(c, c->styles[i].name)))
				s = (int)i;
		if (s < 0)
			return failed(q, d, FONTS_STYLE);
		v = c->styles[s].values;
		for (unsigned int i = 0; i < c->override_count; i++)
			if (c->overrides[i].style == s &&
			    same(q->lang, fonts_str(c, c->overrides[i].lang)))
				apply(&v, &c->overrides[i].values);
		if (q->size)
			v.size = q->size;
		n = lang_families(c, q->lang, list, 0, &out->unmapped);
	} else if (q->family) {
		int f = -1;

		for (unsigned int i = 0; i < c->family_count; i++)
			if (same(q->family, fonts_str(c, c->families[i].id)))
				f = (int)i;
		if (f < 0)
			return failed(q, d, FONTS_FAMILY);
		v.weight = q->weight;
		v.size = q->size;
		v.tnum = q->tnum;
		list[n++] = (uint8_t)f;
		/* A text family still gets the language's families after it, so no language goes
		 * blank; an icon family never does */
		if (!c->families[f].symbol)
			n = lang_families(c, q->lang, list, n, &out->unmapped);
	} else {
		return failed(q, d, FONTS_VALUE);
	}
	if (v.weight < 100 || v.weight > 900 || v.size < 1 || v.size > 512)
		return failed(q, d, FONTS_VALUE);
	e = files(c, list, n, &v, out);
	if (e) {
		uint16_t unmapped = out->unmapped;

		memset(out, 0, sizeof(*out));
		out->unmapped = unmapped;
		return failed(q, d, e);
	}
	out->line_height = v.line_height;
	out->letter_spacing = v.letter_spacing;
	return FONTS_OK;
}
