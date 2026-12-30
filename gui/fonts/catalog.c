// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Read family.txt, stack.txt, styles.txt and the packs' lang.scripts into a font catalog.
 */

/* Every input is a caller buffer read in place, line by line, and never kept: what the catalog
 * keeps is copied into its own pool. The catalog is built in a scratch block of the largest
 * size, then copied into one of its exact size; both come from the caller's allocator. */
#include "fonts/catalog.h"

#include <string.h>

/* What a line of a file holds: its key and value, trimmed, not NUL-terminated */
struct span {
	const char *p;
	size_t n;
};

struct reader {
	const struct fonts_text *text;
	size_t at;
	uint32_t line;
	/* Within a [section] of a language pack */
	bool section;
};

/* The catalog being built, and what only building needs */
struct build {
	struct fonts_catalog *c;
	struct fonts_diagnostic *d;
	/* The source each family came from */
	uint8_t source[FONTS_FAMILIES];
	/* The line each style starts at */
	uint32_t style_line[FONTS_STYLES];
};

static const char *const s_codes[FONTS_SCRIPTS] = {
	[FONTS_LATN] = "Latn", [FONTS_GREK] = "Grek", [FONTS_CYRL] = "Cyrl",
	[FONTS_HANS] = "Hans", [FONTS_HANT] = "Hant", [FONTS_JPAN] = "Jpan",
	[FONTS_KORE] = "Kore", [FONTS_ZSYM] = "Zsym", [FONTS_ZSYE] = "Zsye",
};

const char *fonts_script_code(enum fonts_script script)
{
	return (unsigned int)script < FONTS_SCRIPTS ? s_codes[script] : NULL;
}

const char *fonts_message(enum fonts_error error)
{
	static const char *const messages[] = {
		[FONTS_OK] = "ready",
		[FONTS_SYNTAX] = "not key = value",
		[FONTS_KEY] = "unknown key",
		[FONTS_VALUE] = "invalid value",
		[FONTS_DUPLICATE] = "given twice",
		[FONTS_MISSING] = "required key or file missing",
		[FONTS_SCRIPT] = "unsupported script or script out of place",
		[FONTS_FAMILY] = "unknown font family",
		[FONTS_STYLE] = "unknown text style",
		[FONTS_LIMIT] = "font catalog limit exceeded",
		[FONTS_MEMORY] = "no memory",
	};

	return (unsigned int)error < sizeof(messages) / sizeof(*messages) ? messages[error] :
									    "invalid font catalog";
}

static enum fonts_error fail(struct build *b, enum fonts_error e, const char *path, uint32_t line)
{
	if (b->d->error == FONTS_OK) {
		b->d->error = e;
		b->d->path = path;
		b->d->line = line;
	}
	return e;
}

static enum fonts_error fail_at(struct build *b, enum fonts_error e, const struct reader *r)
{
	return fail(b, e, r->text->path, r->line);
}

/* ---------------------------------------------------------------- spans */

static bool blank(char ch)
{
	return ch == ' ' || ch == '\t' || ch == '\r';
}

static struct span trim(const char *p, size_t n)
{
	while (n && blank(*p)) {
		p++;
		n--;
	}
	while (n && blank(p[n - 1]))
		n--;
	return (struct span){ p, n };
}

static bool is(struct span s, const char *lit)
{
	size_t n = strlen(lit);

	return s.n == n && !memcmp(s.p, lit, n);
}

/* Whether s starts with lit; if so, the rest of s in *rest */
static bool starts(struct span s, const char *lit, struct span *rest)
{
	size_t n = strlen(lit);

	if (s.n < n || memcmp(s.p, lit, n))
		return false;
	*rest = (struct span){ s.p + n, s.n - n };
	return true;
}

static bool lower(char ch)
{
	return ch >= 'a' && ch <= 'z';
}

static bool digit(char ch)
{
	return ch >= '0' && ch <= '9';
}

static bool alnum(char ch)
{
	return lower(ch) || digit(ch) || (ch >= 'A' && ch <= 'Z');
}

/* A family id: lower case letters, digits and '-', starting with a letter or digit */
static bool valid_id(struct span s)
{
	if (!s.n || s.n >= FONTS_NAME || s.p[0] == '-')
		return false;
	for (size_t i = 0; i < s.n; i++)
		if (!lower(s.p[i]) && !digit(s.p[i]) && s.p[i] != '-')
			return false;
	return true;
}

/* A style name: a lower case letter, then letters and digits (numeralLarge) */
static bool valid_style(struct span s)
{
	if (!s.n || s.n >= FONTS_NAME || !lower(s.p[0]))
		return false;
	for (size_t i = 1; i < s.n; i++)
		if (!alnum(s.p[i]))
			return false;
	return true;
}

/* A language code: two or three lower case letters, then '-' or '_' and letters or digits */
static bool valid_lang(struct span s)
{
	size_t i = 0;

	while (i < s.n && lower(s.p[i]))
		i++;
	if (i < 2 || i > 3 || s.n >= FONTS_NAME)
		return false;
	for (; i < s.n; i++)
		if (!alnum(s.p[i]) && s.p[i] != '-' && s.p[i] != '_')
			return false;
	return s.p[s.n - 1] != '-' && s.p[s.n - 1] != '_';
}

/* A file next to family.txt: letters, digits, '.', '-' and '_', ending in .ttf */
static bool valid_file(struct span s)
{
	if (s.n <= 4 || s.n >= FONTS_LABEL || s.p[0] == '.' || memcmp(s.p + s.n - 4, ".ttf", 4))
		return false;
	for (size_t i = 0; i < s.n; i++)
		if (!alnum(s.p[i]) && s.p[i] != '.' && s.p[i] != '-' && s.p[i] != '_')
			return false;
	return true;
}

/* A display name: printable, no control character */
static bool valid_label(struct span s)
{
	if (!s.n || s.n >= FONTS_LABEL)
		return false;
	for (size_t i = 0; i < s.n; i++)
		if ((unsigned char)s.p[i] < ' ' || s.p[i] == 0x7F)
			return false;
	return true;
}

/* A decimal number in [min, max], an optional '-' first */
static bool number(struct span s, long min, long max, long *out)
{
	bool neg = s.n && s.p[0] == '-';
	size_t i = neg ? 1 : 0;
	long v = 0;

	if (i == s.n || s.n - i > 6)
		return false;
	for (; i < s.n; i++) {
		if (!digit(s.p[i]))
			return false;
		v = v * 10 + (s.p[i] - '0');
	}
	v = neg ? -v : v;
	if (v < min || v > max)
		return false;
	*out = v;
	return true;
}

static bool boolean(struct span s, bool *out)
{
	if (is(s, "true") || is(s, "false")) {
		*out = is(s, "true");
		return true;
	}
	return false;
}

/* The script a code names, or FONTS_SCRIPTS */
static unsigned int script(struct span s)
{
	for (unsigned int i = 0; i < FONTS_SCRIPTS; i++)
		if (is(s, s_codes[i]))
			return i;
	return FONTS_SCRIPTS;
}

/*
 * A list of scripts separated by blanks, into out (each once) and *count, or a bit mask in
 * *mask when out is NULL. Zsym only when symbols is set.
 */
static enum fonts_error scripts(struct span s, bool symbols, uint8_t *out, uint8_t *count,
				uint16_t *mask)
{
	uint16_t seen = 0;
	size_t i = 0;

	if (count)
		*count = 0;
	while (i < s.n) {
		size_t start;
		unsigned int code;

		while (i < s.n && blank(s.p[i]))
			i++;
		if (i == s.n)
			break;
		start = i;
		while (i < s.n && !blank(s.p[i]))
			i++;
		code = script((struct span){ s.p + start, i - start });
		if (code == FONTS_SCRIPTS || (code == FONTS_ZSYM && !symbols))
			return FONTS_SCRIPT;
		if (seen & (1u << code))
			return FONTS_DUPLICATE;
		seen |= (uint16_t)(1u << code);
		if (out)
			out[(*count)++] = (uint8_t)code;
	}
	if (mask)
		*mask = seen;
	return FONTS_OK;
}

/* ---------------------------------------------------------------- lines */

/*
 * The next "key = value" of r: 1 with them, 0 at the end, or -1 after failing. Blank lines and
 * '#' comments are left out. A [section] fails unless lenient; lenient, for a language pack,
 * also passes over lines that are not "key = value", longer than FONTS_LINE or holding a NUL,
 * which are the pack loader's to report, and marks the pairs inside a section.
 */
static int next_pair(struct build *b, struct reader *r, bool lenient, struct span *key,
		     struct span *value)
{
	const struct fonts_text *t = r->text;

	while (r->at < t->len) {
		const char *p = t->bytes + r->at;
		const char *nl = memchr(p, '\n', t->len - r->at);
		size_t n = nl ? (size_t)(nl - p) : t->len - r->at;
		const char *eq;
		struct span line;

		r->line++;
		r->at += n + (nl ? 1 : 0);
		if (n > FONTS_LINE || memchr(p, '\0', n)) {
			if (lenient)
				continue;
			fail_at(b, n > FONTS_LINE ? FONTS_LIMIT : FONTS_SYNTAX, r);
			return -1;
		}
		line = trim(p, n);
		if (!line.n || line.p[0] == '#')
			continue;
		if (line.p[0] == '[') {
			if (!lenient) {
				fail_at(b, FONTS_SYNTAX, r);
				return -1;
			}
			r->section = true;
			continue;
		}
		eq = memchr(line.p, '=', line.n);
		if (!eq || eq == line.p) {
			if (lenient)
				continue;
			fail_at(b, FONTS_SYNTAX, r);
			return -1;
		}
		*key = trim(line.p, (size_t)(eq - line.p));
		*value = trim(eq + 1, line.n - (size_t)(eq - line.p) - 1);
		if (!key->n) {
			if (lenient)
				continue;
			fail_at(b, FONTS_SYNTAX, r);
			return -1;
		}
		return 1;
	}
	return 0;
}

static bool open_reader(struct build *b, struct reader *r, const struct fonts_text *t)
{
	*r = (struct reader){ .text = t };
	if (t->len > FONTS_TEXT) {
		fail(b, FONTS_LIMIT, t->path, 0);
		return false;
	}
	if (t->len && !t->bytes) {
		fail(b, FONTS_VALUE, t->path, 0);
		return false;
	}
	return true;
}

/* ---------------------------------------------------------------- the pool */

/* Copy the parts, one after the other, into the pool as one string; its offset, or -1 when the
 * pool is full, which the limits make impossible but is checked. */
static long pool_add(struct build *b, const struct span *parts, size_t count)
{
	struct fonts_catalog *c = b->c;
	size_t n = 0;
	size_t at = c->pool_used;

	for (size_t i = 0; i < count; i++)
		n += parts[i].n;
	if (n + 1 > FONTS_POOL - c->pool_used)
		return -1;
	for (size_t i = 0; i < count; i++) {
		memcpy(c->pool + c->pool_used, parts[i].p, parts[i].n);
		c->pool_used += parts[i].n;
	}
	c->pool[c->pool_used++] = '\0';
	return (long)at;
}

static struct span cstr(const char *s)
{
	return (struct span){ s, s ? strlen(s) : 0 };
}

static long pool_span(struct build *b, struct span s)
{
	return pool_add(b, &s, 1);
}

/* ---------------------------------------------------------------- family.txt */

enum {
	HAVE_NAME = 1u << 0,
	HAVE_WEIGHT = 1u << 1,
	HAVE_TNUM = 1u << 2,
	HAVE_SCRIPTS = 1u << 3,
	HAVE_UPEM = 1u << 4,
	HAVE_ASCENT = 1u << 5,
	HAVE_DESCENT = 1u << 6,
	HAVE_GAP = 1u << 7,
	HAVE_ALL = HAVE_NAME | HAVE_WEIGHT | HAVE_SCRIPTS | HAVE_UPEM | HAVE_ASCENT | HAVE_DESCENT |
		HAVE_GAP,
};

struct pending_file {
	struct span name;
	uint32_t line;
	uint16_t have;
	uint16_t weight;
	uint16_t scripts;
	bool tnum;
};

/* One file.N.<property> = value */
static enum fonts_error file_property(struct build *b, struct reader *r, struct pending_file *f,
				      struct span prop, struct span value)
{
	static const struct {
		const char *name;
		uint16_t bit;
	} props[] = {
		{ "", HAVE_NAME },
		{ ".weight", HAVE_WEIGHT },
		{ ".tnum", HAVE_TNUM },
		{ ".scripts", HAVE_SCRIPTS },
		{ ".unitsPerEm", HAVE_UPEM },
		{ ".ascent", HAVE_ASCENT },
		{ ".descent", HAVE_DESCENT },
		{ ".lineGap", HAVE_GAP },
	};
	uint16_t bit = 0;
	enum fonts_error e;
	long v;

	for (size_t i = 0; i < sizeof(props) / sizeof(*props); i++)
		if (is(prop, props[i].name))
			bit = props[i].bit;
	if (!bit)
		return fail_at(b, FONTS_KEY, r);
	if (f->have & bit)
		return fail_at(b, FONTS_DUPLICATE, r);
	if (!f->have)
		f->line = r->line;
	f->have |= bit;
	switch (bit) {
	case HAVE_NAME:
		if (!valid_file(value))
			return fail_at(b, FONTS_VALUE, r);
		f->name = value;
		f->line = r->line;
		break;
	case HAVE_WEIGHT:
		if (!number(value, 100, 900, &v))
			return fail_at(b, FONTS_VALUE, r);
		f->weight = (uint16_t)v;
		break;
	case HAVE_TNUM:
		if (!boolean(value, &f->tnum))
			return fail_at(b, FONTS_VALUE, r);
		break;
	case HAVE_SCRIPTS:
		e = scripts(value, true, NULL, NULL, &f->scripts);
		if (e)
			return fail_at(b, e, r);
		break;
	case HAVE_UPEM:
		if (!number(value, 16, 16384, &v))
			return fail_at(b, FONTS_VALUE, r);
		break;
	default:
		if (!number(value, -32768, 32767, &v))
			return fail_at(b, FONTS_VALUE, r);
		break;
	}
	return FONTS_OK;
}

static int find_family(const struct fonts_catalog *c, struct span id)
{
	for (unsigned int i = 0; i < c->family_count; i++)
		if (is(id, fonts_str(c, c->families[i].id)))
			return (int)i;
	return -1;
}

static enum fonts_error parse_family(struct build *b, const char *dir, const char *id,
				     const struct fonts_text *t)
{
	struct fonts_catalog *c = b->c;
	struct pending_file files[FONTS_FILES];
	struct fonts_family_entry *fam;
	struct span label = { NULL, 0 };
	struct span key, value, rest;
	struct reader r;
	uint32_t label_line = 0;
	int got;

	memset(files, 0, sizeof(files));
	if (!open_reader(b, &r, t))
		return b->d->error;
	while ((got = next_pair(b, &r, false, &key, &value)) > 0) {
		if (is(key, "family")) {
			if (label_line)
				return fail_at(b, FONTS_DUPLICATE, &r);
			if (!valid_label(value))
				return fail_at(b, FONTS_VALUE, &r);
			label = value;
			label_line = r.line;
		} else if (starts(key, "file.", &rest) && rest.n && digit(rest.p[0])) {
			size_t i = 0;
			unsigned long n = 0;

			while (i < rest.n && digit(rest.p[i]) && i < 4)
				n = n * 10 + (unsigned long)(rest.p[i++] - '0');
			if (i < rest.n && rest.p[i] != '.')
				return fail_at(b, FONTS_KEY, &r);
			if (i > 1 && rest.p[0] == '0')
				return fail_at(b, FONTS_KEY, &r);
			if (n >= FONTS_FILES)
				return fail_at(b, FONTS_LIMIT, &r);
			rest.p += i;
			rest.n -= i;
			if (file_property(b, &r, &files[n], rest, value))
				return b->d->error;
		} else {
			return fail_at(b, FONTS_KEY, &r);
		}
	}
	if (got < 0)
		return b->d->error;
	if (!label_line)
		return fail(b, FONTS_MISSING, t->path, 0);

	if (c->family_count >= FONTS_FAMILIES)
		return fail(b, FONTS_LIMIT, t->path, 0);
	fam = &c->families[c->family_count];
	memset(fam, 0, sizeof(*fam));
	fam->first = c->file_count;
	for (unsigned int n = 0; n < FONTS_FILES; n++) {
		struct pending_file *f = &files[n];
		struct fonts_file_entry *x;
		struct span parts[5];
		long at;

		if (!f->have)
			continue;
		if ((f->have & HAVE_ALL) != HAVE_ALL)
			return fail(b, FONTS_MISSING, t->path, f->line);
		for (unsigned int k = 0; k < n; k++) {
			const struct pending_file *o = &files[k];

			if (!o->have)
				continue;
			if (o->name.n == f->name.n && !memcmp(o->name.p, f->name.p, f->name.n))
				return fail(b, FONTS_DUPLICATE, t->path, f->line);
			if (o->weight == f->weight && o->tnum == f->tnum)
				return fail(b, FONTS_DUPLICATE, t->path, f->line);
		}
		parts[0] = cstr(dir);
		parts[1] = cstr("/");
		parts[2] = cstr(id);
		parts[3] = cstr("/");
		parts[4] = f->name;
		if (parts[0].n + parts[2].n + f->name.n + 2 >= FONTS_PATH)
			return fail(b, FONTS_LIMIT, t->path, f->line);
		at = pool_add(b, parts, 5);
		if (at < 0)
			return fail(b, FONTS_LIMIT, t->path, f->line);
		x = &c->files[c->file_count++];
		x->path = (uint16_t)at;
		x->weight = f->weight;
		x->tnum = f->tnum;
		x->scripts = f->scripts;
		fam->count++;
		if (f->scripts & (1u << FONTS_ZSYM))
			fam->symbol = true;
	}
	if (!fam->count)
		return fail(b, FONTS_MISSING, t->path, 0);
	{
		long at_id = pool_span(b, cstr(id));
		long at_label = pool_span(b, label);

		if (at_id < 0 || at_label < 0)
			return fail(b, FONTS_LIMIT, t->path, 0);
		fam->id = (uint16_t)at_id;
		fam->label = (uint16_t)at_label;
	}
	c->family_count++;
	return FONTS_OK;
}

/* Every source's families, an earlier source's replacing a later one's of the same id */
static enum fonts_error parse_families(struct build *b, const struct fonts_input *in)
{
	for (size_t s = 0; s < in->source_count; s++) {
		const struct fonts_source *src = &in->sources[s];

		if (!src->dir || (src->family_count && !src->families))
			return fail(b, FONTS_VALUE, NULL, 0);
		for (size_t i = 0; i < src->family_count; i++) {
			const struct fonts_family_text *f = &src->families[i];
			struct span id = cstr(f->id);
			int had = find_family(b->c, id);

			if (!valid_id(id))
				return fail(b, FONTS_VALUE, f->text.path, 0);
			if (had >= 0 && b->source[had] == s)
				return fail(b, FONTS_DUPLICATE, f->text.path, 0);
			if (had >= 0)
				continue;
			if (b->c->family_count < FONTS_FAMILIES)
				b->source[b->c->family_count] = (uint8_t)s;
			if (parse_family(b, src->dir, f->id, &f->text))
				return b->d->error;
		}
	}
	return FONTS_OK;
}

/* ---------------------------------------------------------------- stack.txt */

static enum fonts_error parse_stack(struct build *b, const struct fonts_text *t)
{
	struct fonts_catalog *c = b->c;
	struct span key, value, rest;
	bool have_default = false;
	struct reader r;
	int got;

	memset(c->stack, FONTS_NONE, sizeof(c->stack));
	if (!open_reader(b, &r, t))
		return b->d->error;
	while ((got = next_pair(b, &r, false, &key, &value)) > 0) {
		if (is(key, "default")) {
			enum fonts_error e;

			if (have_default)
				return fail_at(b, FONTS_DUPLICATE, &r);
			have_default = true;
			e = scripts(value, false, c->order, &c->order_count, NULL);
			if (e)
				return fail_at(b, e, &r);
		} else if (starts(key, "script.", &rest)) {
			unsigned int s = script(rest);
			int f;

			/* No emoji source exists to give Zsye yet */
			if (s == FONTS_SCRIPTS || s == FONTS_ZSYE)
				return fail_at(b, FONTS_SCRIPT, &r);
			if (c->stack[s] != FONTS_NONE)
				return fail_at(b, FONTS_DUPLICATE, &r);
			f = find_family(c, value);
			if (f < 0)
				return fail_at(b, FONTS_FAMILY, &r);
			/* Icons only for Zsym, and only icons */
			if (c->families[f].symbol != (s == FONTS_ZSYM))
				return fail_at(b, FONTS_SCRIPT, &r);
			c->stack[s] = (uint8_t)f;
		} else {
			return fail_at(b, FONTS_KEY, &r);
		}
	}
	if (got < 0)
		return b->d->error;
	if (!have_default)
		return fail(b, FONTS_MISSING, t->path, 0);
	return FONTS_OK;
}

/* ---------------------------------------------------------------- styles.txt */

/* One <setting> = value into v */
static enum fonts_error style_setting(struct build *b, struct reader *r, struct fonts_values *v,
				      struct span name, struct span value)
{
	uint8_t bit;
	long n;

	if (is(name, "weight"))
		bit = FONTS_SET_WEIGHT;
	else if (is(name, "size"))
		bit = FONTS_SET_SIZE;
	else if (is(name, "lineHeight"))
		bit = FONTS_SET_LINE;
	else if (is(name, "letterSpacing"))
		bit = FONTS_SET_SPACING;
	else if (is(name, "tnum"))
		bit = FONTS_SET_TNUM;
	else
		return fail_at(b, FONTS_KEY, r);
	if (v->set & bit)
		return fail_at(b, FONTS_DUPLICATE, r);
	v->set |= bit;
	switch (bit) {
	case FONTS_SET_WEIGHT:
		if (!number(value, 100, 900, &n))
			return fail_at(b, FONTS_VALUE, r);
		v->weight = (uint16_t)n;
		break;
	case FONTS_SET_SIZE:
		if (!number(value, 1, 512, &n))
			return fail_at(b, FONTS_VALUE, r);
		v->size = (uint16_t)n;
		break;
	case FONTS_SET_LINE:
		if (!number(value, 1, 1024, &n))
			return fail_at(b, FONTS_VALUE, r);
		v->line_height = (uint16_t)n;
		break;
	case FONTS_SET_SPACING:
		if (!number(value, -64, 64, &n))
			return fail_at(b, FONTS_VALUE, r);
		v->letter_spacing = (int16_t)n;
		break;
	default:
		if (!boolean(value, &v->tnum))
			return fail_at(b, FONTS_VALUE, r);
		break;
	}
	return FONTS_OK;
}

/* key split at its dots into up to three parts; the number of parts, 0 for more than three */
static unsigned int split(struct span key, struct span *parts)
{
	unsigned int n = 0;
	size_t start = 0;

	for (size_t i = 0; i <= key.n; i++) {
		if (i < key.n && key.p[i] != '.')
			continue;
		if (n == 3)
			return 0;
		parts[n++] = (struct span){ key.p + start, i - start };
		start = i + 1;
	}
	return n;
}

static int find_style(const struct fonts_catalog *c, struct span name)
{
	for (unsigned int i = 0; i < c->style_count; i++)
		if (is(name, fonts_str(c, c->styles[i].name)))
			return (int)i;
	return -1;
}

/* The styles (<style>.<setting>), then on a second reading the languages' settings
 * (<lang>.<style>.<setting>), so a language may name a style defined further down */
static enum fonts_error parse_styles(struct build *b, const struct fonts_text *t)
{
	struct fonts_catalog *c = b->c;
	struct span key, value, parts[3];
	struct reader r;
	int got;

	if (!open_reader(b, &r, t))
		return b->d->error;
	while ((got = next_pair(b, &r, false, &key, &value)) > 0) {
		unsigned int n = split(key, parts);
		int s;

		if (n == 3)
			continue;
		if (n != 2 || !valid_style(parts[0]))
			return fail_at(b, FONTS_KEY, &r);
		s = find_style(c, parts[0]);
		if (s < 0) {
			long at;

			if (c->style_count >= FONTS_STYLES)
				return fail_at(b, FONTS_LIMIT, &r);
			at = pool_span(b, parts[0]);
			if (at < 0)
				return fail_at(b, FONTS_LIMIT, &r);
			s = c->style_count++;
			memset(&c->styles[s], 0, sizeof(c->styles[s]));
			c->styles[s].name = (uint16_t)at;
			b->style_line[s] = r.line;
		}
		if (style_setting(b, &r, &c->styles[s].values, parts[1], value))
			return b->d->error;
	}
	if (got < 0)
		return b->d->error;
	for (unsigned int s = 0; s < c->style_count; s++) {
		const struct fonts_values *v = &c->styles[s].values;

		if (!(v->set & FONTS_SET_WEIGHT) || !(v->set & FONTS_SET_SIZE))
			return fail(b, FONTS_MISSING, t->path, b->style_line[s]);
	}

	open_reader(b, &r, t);
	while ((got = next_pair(b, &r, false, &key, &value)) > 0) {
		struct fonts_override_entry *o = NULL;
		int s;

		if (split(key, parts) != 3)
			continue;
		if (!valid_lang(parts[0]))
			return fail_at(b, FONTS_KEY, &r);
		s = find_style(c, parts[1]);
		if (s < 0)
			return fail_at(b, FONTS_STYLE, &r);
		for (unsigned int i = 0; i < c->override_count; i++)
			if (c->overrides[i].style == s &&
			    is(parts[0], fonts_str(c, c->overrides[i].lang)))
				o = &c->overrides[i];
		if (!o) {
			long at;

			if (c->override_count >= FONTS_OVERRIDES)
				return fail_at(b, FONTS_LIMIT, &r);
			at = pool_span(b, parts[0]);
			if (at < 0)
				return fail_at(b, FONTS_LIMIT, &r);
			o = &c->overrides[c->override_count++];
			memset(o, 0, sizeof(*o));
			o->lang = (uint16_t)at;
			o->style = (uint8_t)s;
		}
		if (style_setting(b, &r, &o->values, parts[2], value))
			return b->d->error;
	}
	return got < 0 ? b->d->error : FONTS_OK;
}

/* ---------------------------------------------------------------- packs */

static enum fonts_error parse_pack(struct build *b, const struct fonts_pack *p)
{
	struct fonts_catalog *c = b->c;
	struct span lang = cstr(p->lang);
	struct fonts_lang_entry *l;
	struct span key, value;
	bool have = false;
	struct reader r;
	long at;
	int got;

	if (!valid_lang(lang))
		return fail(b, FONTS_VALUE, p->text.path, 0);
	for (unsigned int i = 0; i < c->lang_count; i++)
		if (is(lang, fonts_str(c, c->langs[i].code)))
			return fail(b, FONTS_DUPLICATE, p->text.path, 0);
	if (c->lang_count >= FONTS_PACKS)
		return fail(b, FONTS_LIMIT, p->text.path, 0);
	l = &c->langs[c->lang_count];
	memset(l, 0, sizeof(*l));
	if (!open_reader(b, &r, &p->text))
		return b->d->error;
	while ((got = next_pair(b, &r, true, &key, &value)) > 0) {
		enum fonts_error e;

		if (r.section || !is(key, "lang.scripts"))
			continue;
		if (have)
			return fail_at(b, FONTS_DUPLICATE, &r);
		have = true;
		e = scripts(value, false, l->scripts, &l->count, NULL);
		if (e)
			return fail_at(b, e, &r);
	}
	if (got < 0)
		return b->d->error;
	at = pool_span(b, lang);
	if (at < 0)
		return fail(b, FONTS_LIMIT, p->text.path, 0);
	l->code = (uint16_t)at;
	c->lang_count++;
	return FONTS_OK;
}

/* ---------------------------------------------------------------- the catalog */

static enum fonts_error parse(struct build *b, const struct fonts_input *in)
{
	const struct fonts_text *stack = NULL, *styles = NULL;

	if (in->source_count > FONTS_SOURCES)
		return fail(b, FONTS_LIMIT, NULL, 0);
	if ((in->source_count && !in->sources) || (in->pack_count && !in->packs))
		return fail(b, FONTS_VALUE, NULL, 0);
	if (parse_families(b, in))
		return b->d->error;
	for (size_t s = 0; s < in->source_count; s++) {
		if (!stack)
			stack = in->sources[s].stack;
		if (!styles)
			styles = in->sources[s].styles;
	}
	if (!stack || !styles)
		return fail(b, FONTS_MISSING, NULL, 0);
	if (parse_stack(b, stack) || parse_styles(b, styles))
		return b->d->error;
	for (size_t i = 0; i < in->pack_count; i++)
		if (parse_pack(b, &in->packs[i]))
			return b->d->error;
	return FONTS_OK;
}

struct fonts_catalog *fonts_catalog_build(const struct fonts_input *input,
					  const struct fonts_memory *mem,
					  struct fonts_diagnostic *diagnostic)
{
	struct fonts_diagnostic ignored;
	struct fonts_catalog *scratch, *c = NULL;
	struct build b;

	if (!diagnostic)
		diagnostic = &ignored;
	*diagnostic = (struct fonts_diagnostic){ FONTS_OK, NULL, 0 };
	memset(&b, 0, sizeof(b));
	b.d = diagnostic;
	if (!input || !mem || !mem->alloc || !mem->free) {
		fail(&b, FONTS_VALUE, NULL, 0);
		return NULL;
	}
	scratch = mem->alloc(sizeof(*scratch) + FONTS_POOL);
	if (!scratch) {
		fail(&b, FONTS_MEMORY, NULL, 0);
		return NULL;
	}
	memset(scratch, 0, sizeof(*scratch));
	scratch->mem = *mem;
	scratch->revision = input->revision;
	b.c = scratch;
	if (parse(&b, input) == FONTS_OK) {
		c = mem->alloc(sizeof(*c) + scratch->pool_used);
		if (c)
			memcpy(c, scratch, sizeof(*c) + scratch->pool_used);
		else
			fail(&b, FONTS_MEMORY, NULL, 0);
	}
	mem->free(scratch);
	return c;
}

void fonts_catalog_destroy(struct fonts_catalog *catalog)
{
	if (catalog)
		catalog->mem.free(catalog);
}

uint32_t fonts_catalog_revision(const struct fonts_catalog *catalog)
{
	return catalog ? catalog->revision : 0;
}

size_t fonts_style_count(const struct fonts_catalog *catalog)
{
	return catalog ? catalog->style_count : 0;
}

const char *fonts_style_name(const struct fonts_catalog *catalog, size_t i)
{
	return catalog && i < catalog->style_count ? fonts_str(catalog, catalog->styles[i].name) :
						     NULL;
}
