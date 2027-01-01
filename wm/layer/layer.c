// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The layer stack, bottom first, and the receiver of drags it gives the gestures.
 */
#include "wm/layer.h"
#include "input.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "osal/log.h"

#include <stdbool.h>
#include <stdio.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

#ifdef CONFIG_JANUS_GESTURE_LOG
#define GESTURE_LOG 1
#else
#define GESTURE_LOG 0
#endif

static const struct layer *s_stack[CONFIG_JANUS_LAYER_MAX];
static size_t s_n;
static const struct layer *modal;
/* The one the pages are on */
static lv_obj_t *s_screen;

/* Whether a drag that starts so far in from an edge is one from there */
static bool reaches(const struct layer *layer, int32_t in)
{
	return in < (layer->reach ? layer->reach : CONFIG_JANUS_GESTURE_EDGE_PX);
}

static bool fits(const struct layer *layer, const struct layer_rule *r, const struct gesture *g)
{
	/* The way it goes says from which edge it would be */
	return r->dir == g->dir && (r->edge == LAYER_ANY_EDGE || r->edge == (int)g->edge ||
				    (layer->reach && reaches(layer, g->in)));
}

/*
 * A line for the drag or hold g: who takes it, the layer on top by its rule r, and for what; or
 * why nobody does: no layers, no rule that fits (r is NULL), or the rule did not take it (run is
 * NULL)
 */
static void say(const struct gesture *g, const struct layer *top, const struct layer_rule *r,
		const struct tr_run *run)
{
	static const char *const dirs[] = { "left", "right", "up", "down" };
	static const char *const edges[] = { "none", "left", "right", "top", "bottom" };
	const char *what = r != NULL && r->what != NULL ? r->what : "?";

	char at[48];

	if (g->dir == GESTURE_HOLD)
		snprintf(at, sizeof(at), "hold at %d,%d", (int)g->start.x, (int)g->start.y);
	else
		snprintf(at, sizeof(at), "drag %s from %d,%d, edge %s", dirs[g->dir],
			 (int)g->start.x, (int)g->start.y, edges[g->edge]);
	if (top == NULL)
		LOG_INF("layer: %s: nobody takes it, there are no layers", at);
	else if (r == NULL)
		LOG_INF("layer: %s: nobody takes it, no rule of %s's fits", at, top->name);
	else if (run == NULL)
		LOG_INF("layer: %s: nobody takes it, %s's rule for %s says not now", at, top->name,
			what);
	else
		LOG_INF("layer: %s: %s takes it: %s%s", at, top->name, what,
			run == GESTURE_LATER			       ? ", which is not ready" :
			run == GESTURE_TAKEN && g->dir != GESTURE_HOLD ? ", which moves nothing" :
									 "");
}

/* Whether a drag from that very edge has a rule of the layer's, and the finger is near enough. One
 * from anywhere says nothing of an edge: what is there would wait for every press */
static bool claims(const struct layer *layer, const struct gesture *g)
{
	for (size_t i = 0; layer != NULL && i < layer->nrules; i++) {
		if (layer->rules[i].edge == (int)g->edge)
			return reaches(layer, g->in);
	}
	return false;
}

/* The one that was told of a finger near an edge, and which */
static const struct layer *told;
static enum gesture_edge told_edge;

/* A finger is down: whether one within reach of that edge is the layer's */
static struct tr_run *near(const struct layer *top, const struct gesture *g)
{
	if (!claims(top, g) || (top->near != NULL && !top->near(g->edge, true)))
		return NULL;
	told = top->near != NULL ? top : NULL;
	told_edge = g->edge;
	return top->reach ? GESTURE_SLANTED : GESTURE_TAKEN;
}

/* That is over, which the layer hears that was told */
static void gone(void)
{
	if (told != NULL)
		(void)told->near(told_edge, false);
	told = NULL;
}

/* The first rule of the layer on top that fits takes the drag or the hold, or nobody does */
static struct tr_run *begin(const struct gesture *g)
{
	/* A drag that asks again is still for the layer it asked first, not for one opened since */
	static const struct layer *asked;
	const struct layer *top = layer_top();
	const struct layer_rule *r = NULL;
	struct tr_run *run = NULL;

	if (g->dir == GESTURE_PRESS)
		return near(top, g);
	if (g->dir == GESTURE_GONE) {
		gone();
		return NULL;
	}
	if (g->again && top != asked)
		return NULL;
	asked = top;
	for (size_t i = 0; top != NULL && i < top->nrules && r == NULL; i++) {
		if (fits(top, &top->rules[i], g))
			r = &top->rules[i];
	}
	if (g->trial) {
		run = r != NULL && r->follows ? r->begin(g, r->user) : NULL;
		/* Nothing to move yet: it is asked for once more, and logged, if it is a drag */
		if (run == NULL || run == GESTURE_TAKEN || run == GESTURE_LATER)
			return NULL;
	} else if (r != NULL) {
		run = r->begin(g, r->user);
	}
	/* Asked again and again, it is logged once it is on */
	if (GESTURE_LOG && !(g->again && run == GESTURE_LATER))
		say(g, top, r, run);
	return run;
}

static bool present(const struct layer *l)
{
	for (size_t i = 0; i < s_n; i++) {
		if (s_stack[i] == l)
			return true;
	}
	return false;
}

/* The layers that are there for the moment go, from the top down. One may take others with it */
static void drop_passing(void)
{
	const struct layer *all[CONFIG_JANUS_LAYER_MAX];
	size_t n = s_n;

	for (size_t i = 0; i < n; i++)
		all[i] = s_stack[i];
	while (n-- > 0) {
		if (all[n]->dark == NULL || !present(all[n]))
			continue;
		LOG_INF("layer: %s goes with the light", all[n]->name);
		all[n]->dark();
	}
}

static void screen_changed(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_system_screen *screen = payload;
	bool lit = screen->state == DC_SCREEN_ON;

	(void)topic;
	(void)user;
	gesture_screen(lit);
	if (lit)
		return;
	input_dark();
	drop_passing();
}

int layer_init(void)
{
	int rc = gesture_init(begin);

	if (rc < 0)
		return rc;
	if (rc == 1)
		LOG_INF("layer: no pointer input device, so no gestures");
	if (dc_subscribe(&dc_system_screen, gui_dc_exec(), screen_changed, NULL) == NULL)
		LOG_WRN("layer: cannot follow the screen");
	return 0;
}

void layer_set_screen(lv_obj_t *screen)
{
	s_screen = screen;
}

lv_obj_t *layer_screen(void)
{
	return s_screen != NULL ? s_screen : lv_screen_active();
}

int layer_push(const struct layer *l)
{
	if (l == NULL || modal || s_n == CONFIG_JANUS_LAYER_MAX || present(l))
		return -1;
	s_stack[s_n++] = l;
	return 0;
}

bool layer_modal(void)
{
	return modal != NULL;
}

int layer_push_modal(const struct layer *l)
{
	if (layer_push(l))
		return -1;
	modal = l;
	gesture_cancel_contact();
	return 0;
}

void layer_remove(const struct layer *l)
{
	const struct layer *before = layer_top(), *top;
	size_t i = 0;

	while (i < s_n && s_stack[i] != l)
		i++;
	if (i == s_n)
		return;
	if (modal == l)
		modal = NULL;
	for (s_n--; i < s_n; i++)
		s_stack[i] = s_stack[i + 1];
	top = layer_top();
	if (top != before && top != NULL && top->uncovered != NULL)
		top->uncovered();
}

const struct layer *layer_top(void)
{
	return s_n > 0 ? s_stack[s_n - 1] : NULL;
}

bool layer_input(const struct wm_input *ev)
{
	const struct layer *top = layer_top();

	/* The layer on top alone: a handler that leaves the event ends it, and
	 * a handler that takes the top off the stack is done with it by then. */
	return top && top->input && top->input(top, ev);
}

size_t layer_count(void)
{
	return s_n;
}

const struct layer *layer_at(size_t i)
{
	return i < s_n ? s_stack[i] : NULL;
}
