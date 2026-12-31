// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Templates: "{name[:format][|filter[:arg[:arg]]]...}" references in literal text, compiled once
 * into segments and rendered whenever a value they use changes. "{{" and "}}" stand for literal
 * braces.
 */
#include "gui/text.h"
#include "bind/bind.h"
#include "loader/loader.h"
#include "text/text.h"
#include "text/unicode.h"

#include <stdlib.h>
#include <string.h>

/* Entries rendered with a local value may refer to more entries, but not without end */
#define MAX_DEPTH 3

static int fail(char *err, size_t size, const char *why, const char *what)
{
	if (err)
		lv_snprintf(err, size, "%s: %s", why, what);
	return -1;
}

static int add_seg(struct tpl *t, struct tpl_seg *seg)
{
	struct tpl_seg *n = lv_realloc(t->seg, (t->n + 1) * sizeof(*n));

	if (n == NULL)
		return -1;
	t->seg = n;
	t->seg[t->n++] = *seg;
	return 0;
}

static int add_text(struct tpl *t, const char *s, size_t len)
{
	struct tpl_seg seg = { 0 };

	if (len == 0)
		return 0;
	seg.text = lv_malloc(len + 1);
	if (seg.text == NULL)
		return -1;
	memcpy(seg.text, s, len);
	seg.text[len] = '\0';
	if (add_seg(t, &seg) != 0) {
		lv_free(seg.text);
		return -1;
	}
	return 0;
}

/* One filter, "name[:arg[:arg]]", into f */
static int parse_filter(struct tpl_filter *f, char *s, unsigned int *deps, char *err, size_t esize)
{
	char *arg = strchr(s, ':');
	int nargs = 0;

	if (arg)
		*arg++ = '\0';
	f->def = text_filter_find(s);
	if (f->def == NULL)
		return fail(err, esize, "unknown filter", s);
	while (arg && nargs < 2) {
		char *next = strchr(arg, ':');

		if (next)
			*next++ = '\0';
		lv_snprintf(f->arg[nargs++], TPL_ARG_MAX, "%s", arg);
		arg = next;
	}
	if (arg || nargs != f->def->nargs)
		return fail(err, esize, "wrong number of arguments for", s);
	*deps |= f->def->deps & ~TPL_JOINS;
	return 0;
}

/* The inside of one {...} */
static int parse_ref(struct tpl *t, char *ref, const char *component, char *err, size_t esize)
{
	struct tpl_seg seg = { 0 };
	char *filters = strchr(ref, '|');
	char *fmt;

	if (filters)
		*filters++ = '\0';
	fmt = strchr(ref, ':');
	if (fmt) {
		*fmt++ = '\0';
		seg.zero = fmt[0] == '0';
		for (; *fmt; fmt++) {
			if (*fmt < '0' || *fmt > '9')
				return fail(err, esize, "bad format for", ref);
			seg.width = (uint8_t)(seg.width * 10 + (*fmt - '0'));
		}
	}
	if (ref[0] == '\0')
		return fail(err, esize, "empty reference", "{}");
	if (strcmp(ref, "n") != 0) {
		seg.subj = loader_subject_find(component, ref);
		if (seg.subj == NULL)
			return fail(err, esize, "unknown name", ref);
		if (bind_series(seg.subj) != NULL)
			return fail(err, esize, "a series is no text", ref);
	}
	while (filters) {
		char *next = strchr(filters, '|');

		if (next)
			*next++ = '\0';
		if (seg.nfilters == TPL_MAX_FILTERS)
			return fail(err, esize, "too many filters on", ref);
		if (parse_filter(&seg.f[seg.nfilters++], filters, &t->deps, err, esize) != 0)
			return -1;
		filters = next;
	}
	return add_seg(t, &seg);
}

/* Collect literal text, handing it to the template whenever the buffer is full */
static int lit_put(struct tpl *t, char *lit, size_t size, size_t *nlit, char c)
{
	if (*nlit == size) {
		if (add_text(t, lit, *nlit) != 0)
			return -1;
		*nlit = 0;
	}
	lit[(*nlit)++] = c;
	return 0;
}

int tpl_compile(struct tpl *t, const char *src, const char *component, char *err, size_t err_size)
{
	char lit[128];
	size_t nlit = 0;

	memset(t, 0, sizeof(*t));
	if (err && err_size)
		err[0] = '\0';
	while (*src) {
		if ((src[0] == '{' && src[1] == '{') || (src[0] == '}' && src[1] == '}')) {
			if (lit_put(t, lit, sizeof(lit), &nlit, src[0]) != 0)
				goto err;
			src += 2;
			continue;
		}
		if (src[0] == '}') {
			fail(err, err_size, "unmatched", "}");
			goto err;
		}
		if (src[0] != '{') {
			if (lit_put(t, lit, sizeof(lit), &nlit, *src++) != 0)
				goto err;
			continue;
		}

		/* A reference: flush the text before it, then parse up to the closing brace */
		{
			const char *close = strchr(src, '}');
			char ref[160];

			if (close == NULL || (size_t)(close - src - 1) >= sizeof(ref)) {
				fail(err, err_size, "unterminated reference", src);
				goto err;
			}
			if (add_text(t, lit, nlit) != 0)
				goto err;
			nlit = 0;
			memcpy(ref, src + 1, (size_t)(close - src - 1));
			ref[close - src - 1] = '\0';
			if (parse_ref(t, ref, component, err, err_size) != 0)
				goto err;
			src = close + 1;
		}
	}
	if (add_text(t, lit, nlit) != 0)
		goto err;
	return 0;

err:
	tpl_free(t);
	return -1;
}

void tpl_free(struct tpl *t)
{
	for (size_t i = 0; i < t->n; i++)
		lv_free(t->seg[i].text);
	lv_free(t->seg);
	memset(t, 0, sizeof(*t));
}

size_t tpl_subjects(const struct tpl *t, lv_subject_t **out, size_t max)
{
	size_t n = 0;

	for (size_t i = 0; i < t->n; i++) {
		lv_subject_t *s = t->seg[i].subj;
		bool seen = false;

		if (s == NULL)
			continue;
		for (size_t j = 0; j < n; j++)
			seen |= out[j] == s;
		if (!seen && n < max)
			out[n++] = s;
	}
	return n;
}

/* Number of characters, not bytes, in a UTF-8 string */
static size_t utf8_len(const char *s)
{
	size_t n = 0;

	for (; *s; s++)
		n += ((uint8_t)*s & 0xc0) != 0x80;
	return n;
}

static void append(char *buf, size_t size, size_t *len, const char *s)
{
	size_t n = strlen(s);

	if (*len + 1 >= size)
		return;
	if (n > size - *len - 1)
		n = size - *len - 1;
	memcpy(buf + *len, s, n);
	*len += n;
	buf[*len] = '\0';
}

static void render_ref(const struct tpl_seg *seg, int64_t n, char *out, size_t size, int depth)
{
	struct tval v = { 0 };
	size_t len;

	if (seg->subj == NULL) {
		v.i = n;
	} else if (seg->subj->type == LV_SUBJECT_TYPE_STRING) {
		v.str = true;
		lv_snprintf(v.s, sizeof(v.s), "%s", lv_subject_get_string(seg->subj));
	} else {
		v.i = lv_subject_get_int(seg->subj);
	}
	for (uint8_t i = 0; i < seg->nfilters; i++)
		seg->f[i].def->fn(&v, &seg->f[i], depth);

	if (!v.str) {
		lv_snprintf(out, size, seg->zero ? "%0*lld" : "%*lld", (int)seg->width,
			    (long long)v.i);
		return;
	}
	/* Strings are padded on the left with spaces, counting characters */
	len = utf8_len(v.s);
	out[0] = '\0';
	for (size_t i = len; i < seg->width && i + 1 < size; i++)
		strcat(out, " ");
	strncat(out, v.s, size - strlen(out) - 1);
}

/* Take back the space at the end of buf if it is between two ideographs, the second of them the
 * first character of value */
static void join(char *buf, size_t *len, const char *value)
{
	size_t at = 0, before = *len >= 4 ? *len - 4 : 0;

	if (*len < 4 || buf[*len - 1] != ' ' ||
	    lb_class(utf8_next(value, strlen(value), &at)) != LB_ID ||
	    lb_class(utf8_next(buf, *len - 1, &before)) != LB_ID || before != *len - 1)
		return;
	buf[--*len] = '\0';
}

size_t tpl_render(const struct tpl *t, int64_t n, char *buf, size_t size, int depth)
{
	char part[192];
	size_t len = 0;

	if (size == 0)
		return 0;
	buf[0] = '\0';
	for (size_t i = 0; i < t->n; i++) {
		const struct tpl_seg *seg = &t->seg[i];

		if (seg->text) {
			append(buf, size, &len, seg->text);
			continue;
		}
		render_ref(seg, n, part, sizeof(part), depth);
		if (seg->nfilters && seg->f[seg->nfilters - 1].def->deps & TPL_JOINS)
			join(buf, &len, part);
		append(buf, size, &len, part);
	}
	return len;
}

void tpl_render_string(const char *src, int64_t n, char *buf, size_t size, int depth)
{
	struct tpl t;

	if (depth >= MAX_DEPTH || tpl_compile(&t, src, NULL, NULL, 0) != 0) {
		lv_snprintf(buf, size, "%s", src);
		return;
	}
	tpl_render(&t, n, buf, size, depth + 1);
	tpl_free(&t);
}

size_t gui_text_render(const char *text, int64_t n, char *buf, size_t size)
{
	if (size == 0)
		return 0;
	if (text[0] == '@')
		text = gui_tr(text + 1);
	tpl_render_string(text, n, buf, size, 0);
	return strlen(buf);
}
