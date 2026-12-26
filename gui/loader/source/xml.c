// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Read a bounded XML page into immutable rendering instructions.
 */

/* The only part of the page reader that knows Expat. Never touch the GUI
 * or open files in a handler. Expressions are data, never evaluated here. */
#include "loader/source/grammar.h"

#include <expat.h>
#include <string.h>

struct reader {
	struct ui_document *doc;
	const struct ui_memory *mem;
	ui_cancel_fn cancelled;
	void *owner;
	struct ui_diagnostic *diagnostic;
	XML_Parser parser;
	struct ui_node *tail;
	size_t used;
	unsigned nodes;
	uint8_t depth;
	uint8_t stack[UI_DEPTH];
	/* The open Repeat: its depth, 0 while there is none, its line and its children so far */
	uint8_t repeat;
	uint32_t repeat_line;
	unsigned repeat_children;
};

const struct ui_node *ui_first(const struct ui_document *doc)
{
	return doc ? doc->first : NULL;
}

const struct ui_field *ui_field(const struct ui_node *n, enum ui_key key)
{
	if (n) {
		for (size_t i = 0; i < n->count; i++)
			if (n->fields[i].key == key)
				return &n->fields[i];
	}
	return NULL;
}

const char *ui_text(const struct ui_node *n, enum ui_key key)
{
	const struct ui_field *f = ui_field(n, key);

	return f ? f->text : NULL;
}

const struct ui_node *ui_resource(const struct ui_document *doc, enum ui_kind kind, const char *id)
{
	const struct ui_node *p = ui_first(doc);

	if (!p || !p->next || p->next->kind != UI_RESOURCES || !id)
		return NULL;
	for (p = p->next->next; p && p->depth == 2; p = p->next) {
		const char *name = ui_text(p, UI_ID);

		if (name && p->kind == kind && !strcmp(name, id))
			return p;
	}
	return NULL;
}

void ui_destroy(struct ui_document *doc)
{
	if (doc) {
		const struct ui_node *p = doc->first;

		while (p) {
			const struct ui_node *next = p->next;

			doc->release((void *)p);
			p = next;
		}
		doc->release(doc);
	}
}

const char *ui_message(enum ui_error error)
{
	static const char *const messages[] = {
		[UI_OK] = "ready",
		[UI_INCOMPATIBLE] = "expected Janus Page version 2",
		[UI_SYNTAX] = "invalid UTF-8 XML",
		[UI_LIMIT] = "page limit exceeded",
		[UI_MEMORY] = "no memory",
		[UI_ELEMENT] = "invalid element",
		[UI_ATTRIBUTE] = "invalid attribute",
		[UI_RANGE] = "invalid value",
		[UI_DUPLICATE] = "duplicate identifier",
		[UI_REFERENCE] = "unknown resource",
		[UI_CONFLICT] = "conflicting properties",
		[UI_CANCELLED] = "cancelled",
		[UI_REPEAT_SOURCE] = "invalid Repeat source",
	};

	return (unsigned)error < sizeof(messages) / sizeof(*messages) ? messages[error] :
									"invalid page";
}

static void fail_at(struct reader *r, enum ui_error error, uint32_t line)
{
	if (!r->diagnostic->error) {
		r->diagnostic->line = line;
		r->diagnostic->error = error;
		XML_StopParser(r->parser, XML_FALSE);
	}
}

static void fail(struct reader *r, enum ui_error error)
{
	fail_at(r, error, XML_GetCurrentLineNumber64(r->parser));
}

static bool child_of(enum ui_kind parent, enum ui_kind child)
{
	if (parent == UI_RESOURCES)
		return child >= UI_COLOR && child <= UI_IMAGE_SOURCE;
	if (parent < UI_CONTAINER)
		return false;
	/* A Repeat's child is an element its copies stand for: no When, which has nothing of its
	 * own to style there, and no Repeat */
	if (parent == UI_REPEAT)
		return child >= UI_CONTAINER && child != UI_REPEAT;
	if (child == UI_WHEN)
		return true;
	if (child < UI_CONTAINER)
		return false;
	switch (parent) {
	case UI_LABEL:
	case UI_IMAGE:
	case UI_SWITCH:
	case UI_USE:
	case UI_PICKER:
	case UI_GAUGE:
	case UI_SLIDER:
	case UI_BARS:
	case UI_SPACER:
	case UI_HEADER:
	case UI_NAVIGATION_ROW:
	case UI_VALUE_ROW:
		return false;
	default:
		return true;
	}
}

static const char *store_text(char **dst, const char *p)
{
	char *out = *dst;
	size_t n = strlen(p) + 1;

	memcpy(out, p, n);
	*dst += n;
	return out;
}

/* One allocation holds an element, all its fields and the strings that
 * outlive Expat. Keep the retained representation within one page budget. */
static enum ui_error append(struct reader *r, enum ui_kind kind, const char *custom,
			    const char **attrs)
{
	size_t bytes = sizeof(struct ui_node) + (custom ? strlen(custom) + 1 : 0);
	struct ui_node *n;
	unsigned count = 0;
	enum ui_error error;
	char *text;

	for (const char **a = attrs; *a; a += 2) {
		size_t len = strlen(a[1]);

		if (++count > UI_FIELDS || len > UI_TEXT || strlen(*a) >= 64)
			return UI_LIMIT;
		bytes += sizeof(struct ui_field) + len + 1;
		if (custom)
			bytes += strlen(*a) + 1;
	}
	if (++r->nodes > UI_NODES || bytes > UI_BYTES - r->used)
		return UI_LIMIT;
	n = r->mem->alloc(bytes);
	if (!n)
		return UI_MEMORY;
	*n = (struct ui_node){ .line = XML_GetCurrentLineNumber64(r->parser),
			       .depth = r->depth,
			       .kind = kind,
			       .count = count };
	text = (char *)(n->fields + count);
	if (custom)
		n->custom = store_text(&text, custom);
	for (unsigned i = 0; i < count; i++) {
		const char *name = attrs[2 * i];
		enum ui_key key = ui_key_of(custom, name);

		n->fields[i] = (struct ui_field){
			.key = key,
			.text = store_text(&text, attrs[2 * i + 1]),
		};
		if (key == UI_EXTENSION)
			n->fields[i].extension = store_text(&text, name);
	}
	/* Page is declared before its Resources. Resolve its own properties
	 * only when the local table is complete. A Repeat's child waits for the
	 * values of its items where it refers to them. */
	if (!r->depth)
		error = UI_OK;
	else if (r->repeat && r->depth > r->repeat)
		error = ui_validate_template(r->doc, n);
	else
		error = ui_validate(r->doc, n);
	/* The page itself is shown and hidden by whoever builds it */
	if (!error && kind == UI_WHEN && r->depth == 1 && ui_field(n, UI_HIDDEN))
		error = UI_CONFLICT;
	if (error) {
		r->mem->free(n);
		return error;
	}
	if (r->tail)
		r->tail->next = n;
	else
		r->doc->first = n;
	r->tail = n;
	r->used += bytes;
	r->stack[r->depth++] = kind;
	return UI_OK;
}

static void start(void *user, const char *tag, const char **attrs)
{
	struct reader *r = user;
	enum ui_kind kind;
	enum ui_error error;

	if (r->cancelled && r->cancelled(r->owner)) {
		fail(r, UI_CANCELLED);
		return;
	}
	if (r->depth == UI_DEPTH) {
		fail(r, UI_LIMIT);
		return;
	}
	if (!r->depth) {
		const char *version = NULL;
		const char *as = "Container";

		for (const char **p = attrs; *p; p += 2) {
			if (!strcmp(p[0], "version"))
				version = p[1];
			if (!strcmp(p[0], "as"))
				as = p[1];
		}
		/* Exactly "2": nothing else is a version */
		if (strcmp(tag, "Page") || !version || strcmp(version, "2")) {
			fail(r, UI_INCOMPATIBLE);
			return;
		}
		tag = as;
		kind = ui_kind_of(tag);
		if (kind < UI_CONTAINER || kind == UI_USE || kind == UI_REPEAT) {
			fail(r, UI_ELEMENT);
			return;
		}
	} else {
		enum ui_kind parent = r->stack[r->depth - 1];
		bool misplaced;

		kind = ui_kind_of(tag);
		if (kind == UI_RESOURCES)
			misplaced = r->depth != 1 || r->nodes != 1;
		/* No Repeat within a Repeat, and one child to each: at the line of the element
		 * that is one too many */
		else if (kind == UI_REPEAT && r->repeat)
			misplaced = true;
		else if (parent == UI_REPEAT && r->repeat_children++)
			misplaced = true;
		else
			misplaced = !child_of(parent, kind);
		if (misplaced) {
			fail(r, UI_ELEMENT);
			return;
		}
	}
	error = append(r, kind, kind == UI_CUSTOM ? tag : NULL, attrs);
	if (error) {
		fail(r, error);
		return;
	}
	if (kind == UI_REPEAT) {
		r->repeat = r->depth - 1;
		r->repeat_line = r->tail->line;
		r->repeat_children = 0;
	}
}

static void finish(void *user, const char *tag)
{
	struct reader *r = user;

	(void)tag;
	if (!r->depth)
		return;
	r->depth--;
	/* A Repeat without its child, at the Repeat's line */
	if (r->repeat && r->depth == r->repeat) {
		if (!r->repeat_children)
			fail_at(r, UI_ELEMENT, r->repeat_line);
		r->repeat = 0;
	}
}

static void characters(void *user, const char *p, int length)
{
	for (int i = 0; i < length; i++)
		if (p[i] != ' ' && p[i] != '\t' && p[i] != '\r' && p[i] != '\n') {
			fail(user, UI_SYNTAX);
			break;
		}
}

static void dtd(void *user, const char *name, const char *system_id, const char *public_id,
		int subset)
{
	(void)name;
	(void)system_id;
	(void)public_id;
	(void)subset;
	fail(user, UI_SYNTAX);
}

static void instruction(void *user, const char *target, const char *text)
{
	(void)target;
	(void)text;
	fail(user, UI_SYNTAX);
}

static void declaration(void *user, const char *version, const char *encoding, int standalone)
{
	(void)standalone;
	if (!version || strcmp(version, "1.0") ||
	    (encoding && strcmp(encoding, "UTF-8") && strcmp(encoding, "utf-8")))
		fail(user, UI_SYNTAX);
}

struct ui_document *ui_parse(const void *bytes, size_t len, const struct ui_memory *mem,
			     ui_cancel_fn cancelled, void *owner, struct ui_diagnostic *diagnostic)
{
	XML_Memory_Handling_Suite mm = { mem->alloc, mem->resize, mem->free };
	struct reader r = {
		.mem = mem, .cancelled = cancelled, .owner = owner, .diagnostic = diagnostic
	};

	*diagnostic = (struct ui_diagnostic){ .line = 1 };
	if (!bytes || !len || len > UI_BYTES || memchr(bytes, 0, len)) {
		diagnostic->error = len > UI_BYTES ? UI_LIMIT : UI_SYNTAX;
		return NULL;
	}
	r.doc = mem->alloc(sizeof(*r.doc));
	if (!r.doc) {
		diagnostic->error = UI_MEMORY;
		return NULL;
	}
	*r.doc = (struct ui_document){ .release = mem->free };
	r.parser = XML_ParserCreate_MM("UTF-8", &mm, NULL);
	if (!r.parser) {
		diagnostic->error = UI_MEMORY;
		ui_destroy(r.doc);
		return NULL;
	}
	XML_SetUserData(r.parser, &r);
	XML_SetElementHandler(r.parser, start, finish);
	XML_SetCharacterDataHandler(r.parser, characters);
	XML_SetStartDoctypeDeclHandler(r.parser, dtd);
	XML_SetProcessingInstructionHandler(r.parser, instruction);
	XML_SetXmlDeclHandler(r.parser, declaration);
	if (XML_Parse(r.parser, bytes, len, XML_TRUE) != XML_STATUS_OK && !diagnostic->error) {
		diagnostic->line = XML_GetCurrentLineNumber64(r.parser);
		diagnostic->error = XML_GetErrorCode(r.parser) == XML_ERROR_NO_MEMORY ? UI_MEMORY :
											UI_SYNTAX;
	}
	XML_ParserFree(r.parser);
	r.doc->used = r.used;
	r.doc->nodes = r.nodes;
	if (!diagnostic->error && r.doc->first) {
		diagnostic->error = ui_validate(r.doc, (struct ui_node *)r.doc->first);
		if (diagnostic->error)
			diagnostic->line = r.doc->first->line;
		/* The crown targets of the page, once every element has passed */
		else
			diagnostic->error = ui_crown_targets(r.doc, &diagnostic->line);
	}
	if (diagnostic->error) {
		ui_destroy(r.doc);
		return NULL;
	}
	return r.doc;
}
