// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Construct live widgets in bounded steps and publish only complete trees.
 */
#include "loader/crown.h"
#include "loader/plan.h"
#include "loader/view.h"
#include "osal/log.h"

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

#define ELEMENTS_PER_STEP 3

struct view_builder {
	struct page_plan *plan;
	struct view_builder *child;
	const struct ui_node *cursor;
	lv_obj_t *parent;
	lv_obj_t *objects[UI_DEPTH];
	/* The crown targets of this tree, once it has one; the root carries it from then on, so
	 * it outlives a builder that ends early */
	struct crown_state *crown;
	/* Built for a Use: a component whose root gets no default text style, inheriting from
	 * where it is used */
	bool included;
	bool complete;
};

struct view_builder *view_begin(lv_obj_t *parent, const char *name)
{
	struct view_builder *b = lv_malloc_zeroed(sizeof(*b));

	if (!b)
		return NULL;
	b->plan = plan_find(name);
	if (!b->plan) {
		lv_free(b);
		return NULL;
	}
	b->parent = parent;
	b->cursor = ui_first(plan_source(b->plan));
	return b;
}

static bool build(struct view_builder *b, const struct ui_node *n)
{
	lv_obj_t *parent = n->depth ? b->objects[n->depth - 1] : b->parent;
	lv_obj_t *obj;

	if (n->kind == UI_WHEN)
		return plan_styles(b->plan, n, parent);
	/* A tree's crown targets are those of the page itself: a component is used in many pages,
	 * none of which owes it the crown. Nothing is built for it in a component. */
	if (b->included && crown_declared(n)) {
		LOG_ERR("%s line %u: a component's element declares a crown target",
			plan_name(b->plan), n->line);
		return false;
	}
	obj = plan_control(b->plan, n, parent);
	if (!obj)
		return false;
	b->objects[n->depth] = obj;
	if (!n->depth) {
		lv_obj_set_hidden(obj, true);
		/* Before any style or property of the root: a Style the root names, and its own
		 * properties, win over the default text style */
		if (!b->included)
			plan_default_text(b->plan, n, obj);
	}
	if (!plan_apply(b->plan, n, obj))
		return false;
	/* After the properties, which make the object what the element says, and once the root
	 * is known: a target joins the state the root carries */
	plan_unfocusable(obj);
	if (crown_declared(n) && !crown_register(&b->crown, n, obj, b->objects[0]))
		return false;
	return true;
}

int view_step(struct view_builder *b)
{
	unsigned count = 0;
	int rc;

	if (!b || b->complete)
		return -1;
	rc = plan_prepare(b->plan);
	if (rc <= 0)
		return rc;
	while (b->cursor && count < ELEMENTS_PER_STEP) {
		const struct ui_node *n = b->cursor;

		if (n->kind == UI_USE) {
			lv_obj_t *obj;

			if (count)
				return 0;
			if (!b->child) {
				struct page_plan *plan = plan_child(b->plan, n);

				if (!plan)
					return -1;
				b->child = lv_malloc_zeroed(sizeof(*b->child));
				if (!b->child)
					return -1;
				b->child->parent = b->objects[n->depth - 1];
				b->child->plan = plan;
				b->child->cursor = ui_first(plan_source(plan));
				b->child->included = true;
			}
			rc = view_step(b->child);
			if (rc <= 0)
				return rc;
			obj = view_end(b->child, true);
			b->child = NULL;
			if (!obj || !plan_apply(b->plan, n, obj))
				return -1;
			b->objects[n->depth] = obj;
			b->cursor = n->next;
			break;
		}
		b->cursor = n->next;
		if (n->kind < UI_WHEN)
			continue;
		if (!build(b, n)) {
			LOG_ERR("%s line %u could not build widget", plan_name(b->plan), n->line);
			return -1;
		}
		count++;
	}
	b->complete = !b->cursor;
	return b->complete ? 1 : 0;
}

lv_obj_t *view_end(struct view_builder *b, bool keep)
{
	lv_obj_t *obj;

	if (!b)
		return NULL;
	if (b->child)
		view_end(b->child, false);
	/* A whole tree gets its crown targets in use before it shows: only a complete tree is
	 * kept, and one that is not is deleted below, which frees any state its root carries */
	if (b->crown && keep && b->complete)
		crown_finish(b->crown);
	obj = b->objects[0];
	if (obj) {
		if (keep && b->complete)
			lv_obj_set_hidden(obj, false);
		else {
			lv_obj_delete(obj);
			obj = NULL;
		}
	}
	lv_free(b);
	return obj;
}
