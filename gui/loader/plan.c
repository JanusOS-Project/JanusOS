// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Share immutable page resources between builders and release them with their scope.
 */
#include "loader/plan.h"
#include "bind/bind.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "osal/log.h"
#include "zephyr/preload.h"

#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

struct binding {
	struct binding *next;
	lv_subject_t *subject;
	char name[];
};

/*
 * A <Font>: the plan's reference to the view its labels use, made of the files the resource
 * worker resolved for the <Font> (stage_fonts()). The view holds its own faces.
 */
struct local_font {
	struct local_font *next;
	const char *name;
	const lv_font_t *view;
};

/*
 * A text style of the page, by style name (stage_fonts()): the view it gives an element
 * naming it, with the style's minimum line pitch and its letter spacing in pixels, both 0 where
 * the style sets none. The view holds its own faces.
 */
struct text_style {
	struct text_style *next;
	const char *name;
	const lv_font_t *view;
	int32_t line_height, letter_spacing;
};

struct preset {
	struct preset *next;
	const char *name;
	struct page_style style;
};

struct inclusion {
	struct inclusion *next;
	const struct ui_node *node;
	struct page_plan *child;
};

struct page_plan {
	struct page_plan *next;
	struct staged_file *lease;
	const struct ui_document *source;
	/* Resources are prepared in two passes: fonts, then styles, which may name them */
	const struct ui_node *resources, *pending;
	bool viewed;
	struct binding *subjects;
	struct inclusion *uses;
	const char *path;
	unsigned refs, nodes, levels;
	struct local_font *fonts;
	struct text_style *text_styles;
	struct preset *styles;
	/* The faces of the list being made so far, the plan's until the list's view
	 * is made or the plan goes; and the list being made, with the face of it made next */
	struct font_face *faces[FONT_VIEW_FACES];
	unsigned list, face, face_count;
	/* The default text style of a page's root, body, as a style of the plan's
	 * (plan_default_text()) */
	lv_style_t body;
	bool body_set;
	int status;
	char name[];
};

static struct page_plan *pages;

struct page_plan *plan_find(const char *name)
{
	for (struct page_plan *p = pages; p; p = p->next)
		if (!strcmp(p->name, name))
			return p;
	return NULL;
}

static void release_plan(struct page_plan *p);

struct page_plan *plan_child(const struct page_plan *p, const struct ui_node *node)
{
	for (struct inclusion *i = p->uses; i; i = i->next)
		if (i->node == node)
			return i->child;
	return NULL;
}

/* A Use names an already registered sibling, never a filename. Holding
 * that exact generation until its parent is gone prevents dangling styles
 * and lookup cycles across replacement. Count expanded nodes up front. */
static bool link_child(struct page_plan *p, const struct ui_node *node)
{
	struct page_plan *child = plan_find(ui_text(node, UI_COMPONENT));
	const char *dir = strrchr(p->path, '/');
	struct inclusion *i;
	size_t len;

	if (!child || child->subjects || !dir || child->levels >= 4 ||
	    child->nodes > UI_NODES - p->nodes)
		return false;
	len = dir + 1 - p->path;
	if (strncmp(p->path, child->path, len) || strchr(child->path + len, '/'))
		return false;
	i = lv_malloc(sizeof(*i));
	if (!i)
		return false;
	*i = (struct inclusion){ .next = p->uses, .node = node, .child = child };
	p->uses = i;
	child->refs++;
	p->nodes += child->nodes;
	if (p->levels <= child->levels)
		p->levels = child->levels + 1;
	return true;
}

int plan_register(const char *name, const char *path, const struct ui_document *doc,
		  struct staged_file *lease)
{
	const struct ui_node *resources = ui_first(doc)->next;
	struct page_plan *p;

	p = lv_malloc_zeroed(sizeof(*p) + strlen(name) + strlen(path) + 2);

	if (!p) {
		stage_close(lease);
		return -1;
	}
	strcpy(p->name, name);
	p->path = strcpy(p->name + strlen(name) + 1, path);
	p->refs = 1;
	p->lease = lease;
	p->source = doc;
	if (resources && resources->kind == UI_RESOURCES)
		p->resources = p->pending = resources->next;
	/* The worker expands every Repeat before the document is lent (ui_expand()): one left
	 * is a document that never was, and has no tree to build */
	for (const struct ui_node *n = ui_first(doc); n; n = n->next) {
		p->nodes++;
		if (p->nodes > UI_NODES || n->kind == UI_REPEAT ||
		    (n->kind == UI_USE && !link_child(p, n))) {
			release_plan(p);
			return -1;
		}
	}
	p->next = pages;
	pages = p;
	return 0;
}

const char *plan_name(const struct page_plan *plan)
{
	return plan->name;
}

const struct ui_document *plan_source(const struct page_plan *plan)
{
	return plan->source;
}

void plan_drop(const char *name)
{
	struct page_plan **link = &pages;
	struct page_plan *p;

	while (*link && strcmp((*link)->name, name))
		link = &(*link)->next;
	p = *link;
	if (!p)
		return;
	*link = p->next;
	release_plan(p);
}

static void release_plan(struct page_plan *p)
{
	if (--p->refs)
		return;
	while (p->uses) {
		struct inclusion *i = p->uses;

		p->uses = i->next;
		release_plan(i->child);
		lv_free(i);
	}
	while (p->subjects) {
		struct binding *b = p->subjects;

		p->subjects = b->next;
		lv_subject_delete(b->subject);
		lv_free(b);
	}
	while (p->styles) {
		struct preset *s = p->styles;

		p->styles = s->next;
		for (size_t i = 0; i < PAGE_STATES; i++)
			lv_style_reset(&s->style.state[i]);
		lv_free(s);
	}
	/* Labels are gone: the views go, and faces no other page uses become idle */
	while (p->fonts) {
		struct local_font *f = p->fonts;

		p->fonts = f->next;
		font_view_put(f->view);
		lv_free(f);
	}
	while (p->text_styles) {
		struct text_style *s = p->text_styles;

		p->text_styles = s->next;
		font_view_put(s->view);
		lv_free(s);
	}
	/* A list left half made by a failure or a cancellation */
	for (unsigned i = 0; i < p->face_count; i++)
		font_face_put(p->faces[i]);
	if (p->body_set)
		lv_style_reset(&p->body);
	stage_close(p->lease);
	lv_free(p);
}

static struct binding *globals;

lv_subject_t *plan_lookup(struct page_plan *p, const char *name)
{
	for (struct binding *b = p ? p->subjects : globals; b; b = b->next)
		if (!strcmp(b->name, name))
			return b->subject;
	return NULL;
}

lv_subject_t *plan_bound(const struct page_plan *p, const struct ui_node *node, enum ui_key key,
			 enum plan_take take)
{
	const char *name = ui_text(node, key), *why = NULL;
	lv_subject_t *subject = name ? loader_subject_find(p->name, name) : NULL;

	if (!name)
		return NULL;
	if (!subject)
		why = "there is no such value";
	else if (take != PLAN_SERIES && bind_series(subject))
		why = "a series, which only Bars show";
	else if (take == PLAN_SERIES && !bind_series(subject))
		why = "no series, which Bars show";
	else if (take == PLAN_NUMBER && subject->type != LV_SUBJECT_TYPE_INT)
		why = "no number";
	if (!why)
		return subject;
	LOG_ERR("%s line %u: %s: %s", p->name, node->line, name, why);
	return NULL;
}

int plan_subject(struct page_plan *p, const char *name, lv_subject_t *subject)
{
	struct binding **head = p ? &p->subjects : &globals;
	struct binding *b;

	if (plan_lookup(p, name))
		return -1;
	b = lv_malloc(sizeof(*b) + strlen(name) + 1);
	if (!b)
		return -1;
	strcpy(b->name, name);
	b->subject = subject;
	b->next = *head;
	*head = b;
	return 0;
}

const lv_font_t *plan_font(const struct page_plan *p, const char *name)
{
	for (struct local_font *f = p->fonts; f; f = f->next)
		if (!strcmp(f->name, name))
			return f->view;
#if LV_FONT_MONTSERRAT_14
	if (!strcmp(name, "montserrat_14"))
		return &lv_font_montserrat_14;
#endif
#if LV_FONT_MONTSERRAT_16
	if (!strcmp(name, "montserrat_16"))
		return &lv_font_montserrat_16;
#endif
#if LV_FONT_MONTSERRAT_24
	if (!strcmp(name, "montserrat_24"))
		return &lv_font_montserrat_24;
#endif
#if LV_FONT_MONTSERRAT_32
	if (!strcmp(name, "montserrat_32"))
		return &lv_font_montserrat_32;
#endif
	return NULL;
}

bool plan_text_style(const struct page_plan *p, const char *name, struct plan_text_style *style)
{
	/* Only a text style list answers: a <Font> of the name is a list of another kind */
	for (struct text_style *s = p->text_styles; s; s = s->next)
		if (!strcmp(s->name, name)) {
			*style = (struct plan_text_style){ .view = s->view,
							   .line_height = s->line_height,
							   .letter_spacing = s->letter_spacing };
			return true;
		}
	return false;
}

void plan_default_text(const struct page_plan *p, const struct ui_node *root, lv_obj_t *obj)
{
	/* A root naming a font or a text style takes no default, body list or not: another element
	 * may name the style */
	if (p->body_set && !ui_field(root, UI_TEXT_STYLE) && !ui_field(root, UI_TEXT_FONT))
		lv_obj_add_style(obj, &p->body, LV_PART_MAIN | LV_STATE_DEFAULT);
}

const struct page_style *plan_style(const struct page_plan *p, const char *name)
{
	for (struct preset *s = p->styles; s; s = s->next)
		if (!strcmp(s->name, name))
			return &s->style;
	return NULL;
}

static bool make_style(struct page_plan *p, const struct ui_node *node)
{
	struct preset *s = lv_malloc_zeroed(sizeof(*s));

	if (!s)
		return false;
	s->name = ui_text(node, UI_ID);
	s->next = p->styles;
	p->styles = s;
	for (size_t i = 0; i < PAGE_STATES; i++)
		lv_style_init(&s->style.state[i]);
	return plan_paint(p, node, NULL, &s->style);
}

/* Keep a view under the id of the <Font> it resolves. False for no memory. */
static bool keep_font(struct page_plan *p, const char *name, const lv_font_t *view)
{
	struct local_font *f = lv_malloc(sizeof(*f));

	if (!f)
		return false;
	*f = (struct local_font){ .next = p->fonts, .name = name, .view = view };
	p->fonts = f;
	return true;
}

/* Keep it under the name of the text style, with the style's line pitch and letter spacing */
static bool keep_style(struct page_plan *p, const struct stage_font_list *l, const lv_font_t *view)
{
	struct text_style *s = lv_malloc(sizeof(*s));

	if (!s)
		return false;
	*s = (struct text_style){ .next = p->text_styles,
				  .name = l->name,
				  .view = view,
				  .line_height = l->line_height,
				  .letter_spacing = l->letter_spacing };
	p->text_styles = s;
	return true;
}

/* Whether a face made for the list being made is among the faces the plan holds for it */
static bool face_held(const struct page_plan *p, const struct font_face *face)
{
	for (unsigned i = 0; i < p->face_count; i++)
		if (p->faces[i] == face)
			return true;
	return false;
}

/*
 * The faces of each list the resource worker resolved for the page (stage_fonts()),
 * one a step, and the list's view in the step after its last face: the envelope of its faces,
 * by id for a <Font>'s list and by style for a text style's. The view takes its own face
 * references, so the plan keeps the view only; the faces made so far are the plan's until then.
 * A step makes one thing, a face or a view, and answers 0; the step after the last view answers
 * 1, so that a named Style is never made in the step of a face or a view. -1 when a face or a
 * view could not be made.
 */
static int make_lists(struct page_plan *p)
{
	unsigned count;
	const struct stage_font_list *l;
	struct font_face *face;
	const lv_font_t *view;

	l = stage_fonts(p->lease, &count);
	/* A page that resolves no list, as one under a root naming a built-in font */
	if (!l)
		return 1;
	/* Every list has its view: the step after the one that made the last */
	if (p->list == count)
		return 1;
	l += p->list;
	if (p->face < l->count) {
		/* One face a step, the last of a list too: its view is the next step's */
		face = font_face_get(l->faces[p->face].path, l->faces[p->face].size);
		if (!face)
			return -1;
		p->face++;
		if (face_held(p, face)) {
			/* The same file and size twice in a list adds nothing to its view */
			font_face_put(face);
		} else {
			p->faces[p->face_count++] = face;
		}
		return 0;
	}
	/* The list's faces are all there: its view takes faces of its own, so the plan's
	 * references go whether or not it was made */
	view = font_view_get(p->faces, p->face_count);
	for (unsigned i = 0; i < p->face_count; i++)
		font_face_put(p->faces[i]);
	p->face_count = 0;
	p->face = 0;
	p->list++;
	if (!view)
		return -1;
	if (l->kind == STAGE_FONT_LIST_FONT ? keep_font(p, l->name, view) : keep_style(p, l, view))
		return 0;
	font_view_put(view);
	return -1;
}

/*
 * The root's default text style, body, as one style of the plan's: what plan_paint() gives an
 * element naming the style. The worker resolves body only for a root that names neither a text
 * style nor a font.
 */
static void make_body(struct page_plan *p)
{
	struct plan_text_style body;

	if (!plan_text_style(p, "body", &body))
		return;
	lv_style_init(&p->body);
	plan_set_text_style(NULL, &p->body, &body);
	p->body_set = true;
}

int plan_prepare(struct page_plan *p)
{
	int rc;

	if (p->status)
		return p->status;
	/* Every face first, one a step, so a view can take its whole list */
	if (!p->viewed) {
		rc = make_lists(p);
		if (rc < 0) {
			p->status = -1;
			return -1;
		}
		if (!rc)
			return 0;
		p->viewed = true;
		p->pending = p->resources;
	}
	while (p->pending && p->pending->depth == 2) {
		const struct ui_node *node = p->pending;

		p->pending = node->next;
		if (node->kind != UI_STYLE)
			continue;
		if (!make_style(p, node)) {
			p->status = -1;
			return -1;
		}
		return 0;
	}
	make_body(p);
	p->status = 1;
	return 1;
}
