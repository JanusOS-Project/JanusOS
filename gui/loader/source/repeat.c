// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Expand the Repeats of a parsed page with the items of their sources.
 */

/* A Repeat's source is UTF-8 text: a header line "# fields: <names>", then one item a line with
 * a tab-separated value for each name (docs/architecture/ui-format.md, "Repeated rows"). The
 * caller lends its bytes for the call and nothing keeps a pointer into them. Like the reader,
 * this never opens a file or calls into a widget or an application. */
#include "loader/source/grammar.h"

#include <string.h>

#define HEADER "# fields:"

/* A source as read: the names of its header and its items, each a range of the lent bytes */
struct source {
	const char *names, *names_end;
	const char *items, *end;
	unsigned fields, count;
};

/* The start of the first sequence from p to end that is not well-formed UTF-8 as Expat takes a
 * page's (no overlong form, no surrogate and nothing above U+10FFFF), or NULL when all is */
static const unsigned char *utf8(const unsigned char *p, const unsigned char *end)
{
	while (p < end) {
		const unsigned char *start = p;
		unsigned c = *p++, more;
		uint32_t cp, least;

		if (c < 0x80)
			continue;
		if (c >= 0xc2 && c <= 0xdf) {
			more = 1;
			cp = c & 0x1f;
			least = 0x80;
		} else if (c >= 0xe0 && c <= 0xef) {
			more = 2;
			cp = c & 0x0f;
			least = 0x800;
		} else if (c >= 0xf0 && c <= 0xf4) {
			more = 3;
			cp = c & 0x07;
			least = 0x10000;
		} else {
			return start;
		}
		if ((size_t)(end - p) < more)
			return start;
		for (; more; more--, p++) {
			if ((*p & 0xc0) != 0x80)
				return start;
			cp = cp << 6 | (*p & 0x3f);
		}
		if (cp < least || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
			return start;
	}
	return NULL;
}

/* The end of the line at p, without its "\n" or "\r\n", and in *next where the next one
 * starts: end after the last */
static const char *line_end(const char *p, const char *end, const char **next)
{
	const char *nl = memchr(p, '\n', end - p);
	const char *e = nl ? nl : end;

	*next = nl ? nl + 1 : end;
	if (e > p && e[-1] == '\r')
		e--;
	return e;
}

/* A field's name: a letter, then letters, digits and '_' */
static bool name_char(char c, bool first)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (!first && ((c >= '0' && c <= '9') || c == '_'));
}

/* The index of the first field of the header called name, of n bytes, or -1 */
static int field_index(const struct source *s, const char *name, size_t n)
{
	const char *p = s->names;
	int index = 0;

	while (p < s->names_end) {
		const char *q;

		while (p < s->names_end && *p == ' ')
			p++;
		if (p == s->names_end)
			break;
		for (q = p; q < s->names_end && *q != ' '; q++)
			;
		if ((size_t)(q - p) == n && !memcmp(p, name, n))
			return index;
		index++;
		p = q;
	}
	return -1;
}

/* The bytes of a source read into s: within UI_REPEAT_BYTES and UI_REPEAT_ITEMS (UI_LIMIT);
 * UTF-8 without NUL, the header with at least one name, each name once, then one item a line,
 * none blank, each with a value for each name (UI_REPEAT_SOURCE otherwise). The last line may
 * end the source without its end of line. On failure *fault is where in bytes the reader
 * stopped: their start for their size or the header, the NUL or the malformed sequence, else
 * the start of the item. The page's diagnostic names the Repeat; tools/repeat_tool.c, which
 * builds this file for the host, gives the source's line. */
static enum ui_error read_source(const char *bytes, size_t len, struct source *s,
				 const char **fault)
{
	const char *end = bytes + len, *p, *e, *next;

	*fault = bytes;
	if (len > UI_REPEAT_BYTES)
		return UI_LIMIT;
	p = memchr(bytes, 0, len);
	if (!p)
		p = (const char *)utf8((const unsigned char *)bytes, (const unsigned char *)end);
	if (p) {
		*fault = p;
		return UI_REPEAT_SOURCE;
	}
	e = line_end(bytes, end, &next);
	if ((size_t)(e - bytes) < sizeof(HEADER) - 1 || memcmp(bytes, HEADER, sizeof(HEADER) - 1))
		return UI_REPEAT_SOURCE;
	*s = (struct source){
		.names = bytes + sizeof(HEADER) - 1, .names_end = e, .items = next, .end = end
	};
	/* Each name after one or more spaces */
	for (p = s->names; p < e;) {
		const char *q;

		if (*p != ' ')
			return UI_REPEAT_SOURCE;
		while (p < e && *p == ' ')
			p++;
		if (p == e)
			break;
		for (q = p; q < e && *q != ' '; q++)
			if (!name_char(*q, q == p))
				return UI_REPEAT_SOURCE;
		if (field_index(s, p, q - p) != (int)s->fields)
			return UI_REPEAT_SOURCE;
		s->fields++;
		p = q;
	}
	if (!s->fields)
		return UI_REPEAT_SOURCE;
	for (p = s->items; p < end; p = next) {
		unsigned tabs = 0;

		*fault = p;
		e = line_end(p, end, &next);
		if (e == p)
			return UI_REPEAT_SOURCE;
		for (const char *q = p; q < e; q++)
			tabs += *q == '\t';
		if (tabs + 1 != s->fields)
			return UI_REPEAT_SOURCE;
		if (++s->count > UI_REPEAT_ITEMS)
			return UI_LIMIT;
	}
	return UI_OK;
}

/* The value of field index of the item from line to e, which read_source() found whole */
static void value_of(const char *line, const char *e, int index, const char **value, size_t *n)
{
	const char *tab;

	for (; index > 0; index--)
		line = (const char *)memchr(line, '\t', e - line) + 1;
	tab = memchr(line, '\t', e - line);
	*value = line;
	*n = (tab ? tab : e) - line;
}

static void put(char *out, size_t *n, const char *p, size_t len)
{
	if (out)
		memcpy(out + *n, p, len);
	*n += len;
}

/* text with each {item.<field>} replaced by that field of the item from line to e, written to
 * out unless it is NULL. Without an item (line NULL) only the references are checked. Returns the
 * length, or -1 when a reference names no field of s. */
static long substitute(const struct source *s, const char *text, const char *line, const char *e,
		       char *out)
{
	const char *p = text, *mark;
	size_t n = 0;

	while ((mark = strstr(p, UI_ITEM_MARK))) {
		const char *name = mark + sizeof(UI_ITEM_MARK) - 1;
		const char *close = strchr(name, '}');
		const char *value;
		size_t len;
		int index;

		if (!close)
			return -1;
		index = field_index(s, name, close - name);
		if (index < 0)
			return -1;
		put(out, &n, p, mark - p);
		if (line) {
			value_of(line, e, index, &value, &len);
			put(out, &n, value, len);
		}
		p = close + 1;
	}
	put(out, &n, p, strlen(p));
	return (long)n;
}

/*
 * One copy of the template element t for the item from line to e, a level up, laid out as the
 * reader lays out an element: the element, its fields and their strings in one allocation of at
 * most room bytes, else UI_LIMIT. A value that refers to an item is the item's, a string still
 * to be checked; any other is copied with what the reader made of it. A value longer than
 * UI_TEXT fails at t's line, in *at.
 */
static struct ui_node *copy(const struct ui_node *t, const struct source *s, const char *line,
			    const char *e, const struct ui_memory *mem, size_t room, size_t *bytes,
			    enum ui_error *error, uint32_t *at)
{
	size_t size = sizeof(*t) + t->count * sizeof(struct ui_field) +
		      (t->custom ? strlen(t->custom) + 1 : 0);
	struct ui_node *n;
	char *text;

	for (unsigned i = 0; i < t->count; i++) {
		const struct ui_field *f = &t->fields[i];
		long len = substitute(s, f->text, line, e, NULL);

		if (len > (long)UI_TEXT) {
			*at = t->line;
			*error = UI_LIMIT;
			return NULL;
		}
		size += len + 1 + (f->extension ? strlen(f->extension) + 1 : 0);
	}
	if (size > room) {
		*error = UI_LIMIT;
		return NULL;
	}
	n = mem->alloc(size);
	if (!n) {
		*error = UI_MEMORY;
		return NULL;
	}
	*n = (struct ui_node){
		.line = t->line, .kind = t->kind, .depth = t->depth - 1, .count = t->count
	};
	text = (char *)(n->fields + t->count);
	if (t->custom) {
		n->custom = strcpy(text, t->custom);
		text += strlen(text) + 1;
	}
	for (unsigned i = 0; i < t->count; i++) {
		const struct ui_field *f = &t->fields[i];
		bool item = strstr(f->text, UI_ITEM_MARK) != NULL;
		long len = substitute(s, f->text, line, e, text);

		n->fields[i] = (struct ui_field){
			.key = f->key,
			.text = text,
			.number = item ? 0 : f->number,
			.unit = item ? UI_STRING : f->unit,
		};
		text[len] = '\0';
		text += len + 1;
		if (f->extension) {
			n->fields[i].extension = strcpy(text, f->extension);
			text += strlen(text) + 1;
		}
	}
	*bytes = size;
	return n;
}

/*
 * Expand the Repeat at *link: read its source, check every reference of its child against the
 * source's names, whatever the number of items, then put the copies of the child, item by item,
 * where the Repeat and its child were, and free those. The copies count against UI_NODES in
 * place of the Repeat and its child, and their bytes against UI_BYTES with the page as read,
 * which bounds the peak while both are held. Each copy is then checked as the reader checks an
 * element. *at is left at the link after the last copy. On failure before the copies are in
 * place they are freed and the document is as it was; after, it holds them; it is whole either
 * way. *line is the Repeat's line unless an element of its child is at fault.
 */
static enum ui_error expand(struct ui_document *doc, const struct ui_memory *mem,
			    const struct ui_node ***at, ui_source_fn source, ui_cancel_fn cancelled,
			    void *owner, uint32_t *line)
{
	const struct ui_node **link = *at, *repeat = *link, *after, *t, *head = NULL;
	const struct ui_node **tail = &head;
	const char *bytes, *item, *e, *next;
	/* Where read_source() stopped, not used: the diagnostic names the Repeat */
	const char *fault;
	struct ui_node *n;
	struct source s;
	size_t len, used = doc->used, size;
	/* The elements of the child */
	unsigned child = 0, nodes;
	enum ui_error error;

	*line = repeat->line;
	for (after = repeat->next; after && after->depth > repeat->depth; after = after->next)
		child++;
	if (!source(owner, ui_text(repeat, UI_SOURCE), &bytes, &len))
		return UI_REFERENCE;
	error = read_source(bytes, len, &s, &fault);
	if (error)
		return error;
	for (t = repeat->next; t != after; t = t->next)
		for (unsigned i = 0; i < t->count; i++)
			if (substitute(&s, t->fields[i].text, NULL, NULL, NULL) < 0) {
				*line = t->line;
				return UI_REFERENCE;
			}
	nodes = doc->nodes - 1 - child + s.count * child;
	if (nodes > UI_NODES)
		return UI_LIMIT;
	for (item = s.items; item < s.end; item = next) {
		if (cancelled && cancelled(owner)) {
			error = UI_CANCELLED;
			goto fail;
		}
		e = line_end(item, s.end, &next);
		for (t = repeat->next; t != after; t = t->next) {
			n = copy(t, &s, item, e, mem, UI_BYTES - used, &size, &error, line);
			if (!n)
				goto fail;
			used += size;
			*tail = n;
			tail = &n->next;
		}
	}
	/* In place of the Repeat and its child, which go */
	*tail = after;
	*link = head;
	for (t = repeat; t != after; t = repeat) {
		repeat = t->next;
		doc->release((void *)t);
	}
	doc->nodes = nodes;
	doc->used = used;
	for (t = head; t != after; t = t->next) {
		error = ui_validate(doc, (struct ui_node *)t);
		if (error) {
			*line = t->line;
			return error;
		}
	}
	if (head != after)
		*at = tail;
	return UI_OK;
fail:
	*tail = NULL;
	while (head) {
		t = head->next;
		mem->free((void *)head);
		head = t;
	}
	return error;
}

enum ui_error ui_expand(struct ui_document *doc, const struct ui_memory *mem, ui_source_fn source,
			ui_cancel_fn cancelled, void *owner, struct ui_diagnostic *diagnostic)
{
	/* The document's elements are its own allocations: its links are written here, before the
	 * document is lent to anyone */
	const struct ui_node **link = &doc->first;
	enum ui_error error = UI_OK;
	uint32_t line = 0;
	bool expanded = false;

	while (*link && !error) {
		if ((*link)->kind != UI_REPEAT) {
			link = (const struct ui_node **)&(*link)->next;
			continue;
		}
		error = expand(doc, mem, &link, source, cancelled, owner, &line);
		expanded = true;
	}
	/* The copies are the page's crown targets now, as if each were written in the page */
	if (!error && expanded)
		error = ui_crown_targets(doc, &line);
	*diagnostic = (struct ui_diagnostic){ .error = error, .line = error ? line : 0 };
	return error;
}
