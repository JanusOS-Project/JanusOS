// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The root: the strip, and three cells, the place in the middle and its neighbours, each with its
 * page, an app's home page or a system page, built or not. A cell past either end of the strip
 * stays empty. A system page's cell has no app, so that sliding it into the middle leaves none in
 * front. A finger held still on the page in the middle is the system page's, if it has a use for
 * holds; on an app's page it is LVGL's, the app's own long press. A drag up from the lower edge is
 * the provider's, where it says that it could take one. A crown press is the
 * provider's and a crown turn the page in the middle's, both through the provider.
 *
 * The cells keep their pages for as long as the strip stays where it is. A page the provider finds
 * stale, as after a change of the language, is built again out of sight and takes the old one's
 * place whole, in one turn: scrolled to its start, with the crown targets a new page has. What an
 * app keeps in its topics is in both.
 */
#include "wm/root.h"

#include "gui/gesture.h"
#include "gui/gui.h"
#include "gui/still.h"
#include "gui/text.h"
#include "gui/transition.h"
#include "osal/log.h"
#include "wm/layer.h"

#include <stdbool.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

enum {
	LEFT,
	MIDDLE,
	RIGHT
};

static const struct root_entry *s_strip;
static const struct root_ops *s_ops;
static size_t s_n;
static size_t s_index;
static struct root_view s_cell[3];
/* A new neighbour is to be built, once the frame due is drawn */
static bool paused;
static uintptr_t generation;
static struct root_view pending;

static struct tr_run *next(const struct gesture *g, void *user);
static struct tr_run *prev(const struct gesture *g, void *user);
static struct tr_run *hold(const struct gesture *g, void *user);
static struct tr_run *rise(const struct gesture *g, void *user);

/*
 * How far above the lower edge a drag up still starts there, in px. A finger comes over the round
 * rim of the glass, which sees it 30 to 60 px further in, and another 25 if a report of a quick one
 * is lost. Nothing else on the page that has one from there, the watch face, is for a drag up. One
 * across stays the strip's
 */
#define BELOW_PX 120

static const struct layer_rule s_root_rules[] = {
	{ GESTURE_LEFT, LAYER_ANY_EDGE, next, NULL, "next app", true },
	{ GESTURE_RIGHT, LAYER_ANY_EDGE, prev, NULL, "previous app", true },
	{ GESTURE_HOLD, LAYER_ANY_EDGE, hold, NULL, "hold", false },
	{ GESTURE_UP, GESTURE_EDGE_BOTTOM, rise, NULL, "from below", true },
};

/*
 * A crown press on the root is the provider's, and a turn is the middle cell's page's, through
 * the provider too: without the operation, or with no page in the middle, a turn is nobody's.
 */
static bool input(const struct layer *layer, const struct wm_input *ev)
{
	(void)layer;
	if (ev->kind == WM_INPUT_CROWN_PRESS)
		return s_ops->press && s_ops->press();
	if (ev->kind == WM_INPUT_CROWN_TURN)
		return s_ops->turn && s_cell[MIDDLE].host && s_ops->turn(s_cell[MIDDLE], ev);
	return false;
}

/* Whether a drag up from the lower edge could be the provider's now, with a finger down there */
static bool near(enum gesture_edge edge, bool down)
{
	if (edge != GESTURE_EDGE_BOTTOM || !s_ops->near)
		return false;
	return (!down || !s_ops->blocked()) && s_ops->near(&s_strip[s_index], down);
}

static const struct layer s_root_layer = { .name = "root",
					   .rules = s_root_rules,
					   .nrules = sizeof(s_root_rules) / sizeof(s_root_rules[0]),
					   .reach = BELOW_PX,
					   .input = input,
					   .near = near,
					   .uncovered = root_refresh };

static struct root_view cell_of(size_t i)
{
	struct root_view v = s_ops->build(&s_strip[i]);

	if (!v.host)
		LOG_ERR("root: cannot build slot %u", (unsigned)i);
	return v;
}

/* Never publish a partial tree. Cancel before changing the indices or
 * lending an adjacent page to a covering layer. */
static void cancel_build(void)
{
	generation++;
	gui_cancel(&pending);
	if (pending.handle)
		s_ops->drop(pending);
	pending = (struct root_view){ 0 };
}

/* What a swipe can show while the strip is on top: the page in the middle and its neighbours. The
 * way on comes before the way back where there is no room for both */
static void expect_swipe(void)
{
	static const int order[] = { MIDDLE, RIGHT, LEFT };
	lv_obj_t *pages[GUI_STILL_PAGES];
	unsigned int n = 0;

	if (paused || layer_top() != &s_root_layer)
		return;
	for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
		if (s_cell[order[i]].host)
			pages[n++] = s_cell[order[i]].host;
	}
	gui_still_pages(pages, n);
}

static bool stale(struct root_view view)
{
	return view.handle && s_ops->advance && s_ops->stale && s_ops->stale(view);
}

/* The cell whose page is to be built again next, the one in the middle first; -1 for none */
static int stale_cell(void)
{
	static const int order[] = { MIDDLE, RIGHT, LEFT };

	for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
		if (s_cell[order[i]].host && stale(s_cell[order[i]]))
			return order[i];
	}
	return -1;
}

/*
 * Build a stale page's successor, a step in each turn that has nothing else to do (gui_defer()):
 * no slide, no motion of the launcher, no input waiting. It takes the cell in a step of its own,
 * once it is complete, all its texts there, and no finger is down on the page it replaces. While a
 * layer covers the root, whose page may be under others or lent, nothing changes hands: uncovered,
 * the root looks again.
 */
static void renew(void *unused)
{
	int side = stale_cell();
	struct root_view old;
	size_t i;

	(void)unused;
	if (pending.handle && (side < 0 || stale(pending) || layer_top() != &s_root_layer))
		cancel_build();
	if (side < 0 || paused || layer_top() != &s_root_layer)
		return;
	i = s_index + (size_t)side - MIDDLE;
	if (!pending.host) {
		if (s_ops->advance(&s_strip[i], &pending) < 0) {
			LOG_ERR("root: cannot build slot %u again, its page stays", (unsigned)i);
			cancel_build();
			return;
		}
	} else if (gui_text_settled(pending.host) && !gui_pressed()) {
		old = s_cell[side];
		/* Where the old one is among the pages: what lies over it lies over the new */
		lv_obj_move_to_index(pending.host, lv_obj_get_index(old.host));
		lv_obj_set_hidden(pending.host, lv_obj_is_hidden(old.host));
		s_cell[side] = pending;
		pending = (struct root_view){ 0 };
		s_ops->drop(old);
		expect_swipe();
		LOG_INF("root: slot %u built again", (unsigned)i);
	}
	if (gui_defer(renew, &pending))
		cancel_build();
}

static void build(void *unused)
{
	int side, rc;
	size_t i;
	(void)unused;
	if (paused)
		return;
	if (stale(pending))
		cancel_build();
	if (s_index && !s_cell[LEFT].host) {
		side = LEFT;
		i = s_index - 1;
	} else if (s_index + 1 < s_n && !s_cell[RIGHT].host) {
		side = RIGHT;
		i = s_index + 1;
	} else {
		if (stale_cell() >= 0)
			gui_defer(renew, &pending);
		return;
	}
	if (s_ops->advance) {
		rc = s_ops->advance(&s_strip[i], &pending);
		if (rc < 0) {
			LOG_ERR("root: cannot prepare slot %u", (unsigned)i);
			cancel_build();
			return;
		}
		if (rc) {
			s_cell[side] = pending;
			pending = (struct root_view){ 0 };
		}
	} else {
		s_cell[side] = cell_of(i);
		if (!s_cell[side].host)
			return;
	}
	if (gui_schedule(build, &pending, true))
		cancel_build();
	/* A swipe may have come before the page it is for */
	if (s_cell[side].host) {
		expect_swipe();
		gesture_retry();
	}
}

static void after_slide(void *token)
{
	if ((uintptr_t)token == generation && !paused)
		gui_schedule(build, &pending, true);
}

void root_pause(bool pause)
{
	cancel_build();
	paused = pause;
	expect_swipe();
	if (!paused && s_strip)
		gui_schedule(build, &pending, true);
}

void root_refresh(void)
{
	expect_swipe();
	if (s_strip && !paused && (stale(pending) || stale_cell() >= 0))
		gui_schedule(build, &pending, true);
}

/*
 * The end of a slide: if the neighbour came in, it is in front, the cells move along by one,
 * and the page that left them goes. Its replacement is built once the frame the slide ends on is
 * drawn. Its handle stays private until layout is complete.
 */
static void done(void *user, bool completed)
{
	int side = (int)(intptr_t)user;

	if (!completed)
		return;
	/* None in front if it is a system page */
	if (s_ops->activate(&s_strip[side == RIGHT ? s_index + 1 : s_index - 1])) {
		lv_obj_set_hidden(s_cell[side].host, true);
		lv_obj_set_hidden(s_cell[MIDDLE].host, false);
		return;
	}
	cancel_build();
	if (side == RIGHT) {
		s_ops->drop(s_cell[LEFT]);
		s_cell[LEFT] = s_cell[MIDDLE];
		s_cell[MIDDLE] = s_cell[RIGHT];
		s_cell[RIGHT] = (struct root_view){ 0 };
		s_index++;
	} else {
		s_ops->drop(s_cell[RIGHT]);
		s_cell[RIGHT] = s_cell[MIDDLE];
		s_cell[MIDDLE] = s_cell[LEFT];
		s_cell[LEFT] = (struct root_view){ 0 };
		s_index--;
	}
	expect_swipe();
	if (gui_after_frame(after_slide, (void *)generation))
		after_slide((void *)generation);
}

/*
 * The neighbour on one side slides in after the finger, once it is built. A drag across is the
 * strip's with nothing to slide in, too, past its end or while a launch is on: the page under the
 * finger has no part in it
 */
static struct tr_run *slide_in(int side, enum tr_from from)
{
	if (s_ops->blocked() || (side == LEFT ? s_index == 0 : s_index + 1 == s_n))
		return GESTURE_TAKEN;
	if (s_cell[side].host == NULL)
		return GESTURE_LATER;
	return tr_start(s_cell[side].host, s_cell[MIDDLE].host, from, TR_DRAG, done,
			(void *)(intptr_t)side);
}

static struct tr_run *next(const struct gesture *g, void *user)
{
	(void)g;
	(void)user;
	return slide_in(RIGHT, TR_FROM_RIGHT);
}

static struct tr_run *prev(const struct gesture *g, void *user)
{
	(void)g;
	(void)user;
	return slide_in(LEFT, TR_FROM_LEFT);
}

/* A finger held on the page in the middle, when it is built and a system page's that holds */
static struct tr_run *hold(const struct gesture *g, void *user)
{
	(void)g;
	(void)user;
	if (s_ops->blocked() || !s_cell[MIDDLE].host)
		return NULL;
	return s_ops->hold(&s_strip[s_index]) == 0 ? GESTURE_TAKEN : NULL;
}

/* A finger goes up from the lower edge */
static struct tr_run *rise(const struct gesture *g, void *user)
{
	(void)user;
	return s_ops->rise && !s_ops->blocked() ? s_ops->rise(&s_strip[s_index], g) : NULL;
}

int root_attach(const struct root_entry *strip, size_t n, size_t center, const struct root_ops *ops)
{
	if (!strip || center >= n || s_strip || !ops || !ops->build || !ops->activate ||
	    !ops->drop || !ops->hold || !ops->blocked)
		return -1;
	s_strip = strip;
	s_ops = ops;
	s_n = n;
	s_index = center;
	s_cell[MIDDLE] = cell_of(center);
	if (!s_cell[MIDDLE].host || layer_push(&s_root_layer))
		goto fail;
	if (s_ops->activate(&strip[center])) {
		layer_remove(&s_root_layer);
		goto fail;
	}
	/* App neighbours need an asynchronous stage lease even at boot.
	 * Give the first frame to the center before building either side. */
	if (s_ops->advance) {
		if (gui_after_frame(after_slide, (void *)generation))
			after_slide((void *)generation);
	} else {
		if (center)
			s_cell[LEFT] = cell_of(center - 1);
		if (center + 1 < n)
			s_cell[RIGHT] = cell_of(center + 1);
	}
	lv_obj_set_hidden(s_cell[MIDDLE].host, false);
	return 0;
fail:
	s_ops->drop(s_cell[MIDDLE]);
	s_cell[MIDDLE] = (struct root_view){ 0 };
	s_strip = NULL;
	s_ops = NULL;
	s_n = s_index = 0;
	return -1;
}

const char *root_current(void)
{
	return root_app(s_index);
}

size_t root_size(void)
{
	return s_n;
}

const char *root_app(size_t i)
{
	return i < s_n ? s_strip[i].app : NULL;
}

const struct pm_sys_page *root_sys(size_t i)
{
	return i < s_n ? s_strip[i].sys : NULL;
}

size_t root_index(void)
{
	return s_index;
}

lv_obj_t *root_host(size_t i)
{
	if (i >= s_n || i + 1 < s_index || i > s_index + 1)
		return NULL;
	return s_cell[i + 1 - s_index].host;
}

/* Jump under an opaque menu. Build the destination before dropping any
 * old views so an allocation failure leaves the original strip intact. */
int root_focus(size_t i)
{
	struct root_view next[3] = { 0 };
	if (i >= s_n || s_ops->blocked())
		return -1;
	if (i == s_index)
		return 0;
	for (size_t j = 0; j < 3; j++) {
		size_t k = i + j;
		if (k >= s_index && k - s_index < 3)
			next[j] = s_cell[k - s_index];
	}
	if (!next[MIDDLE].host)
		next[MIDDLE] = cell_of(i);
	if (!next[MIDDLE].host)
		return -1;
	for (size_t j = 0; j < 3; j++) {
		size_t k = s_index + j;
		if (k < i || k - i >= 3)
			s_ops->drop(s_cell[j]);
	}
	for (size_t j = 0; j < 3; j++)
		s_cell[j] = next[j];
	s_index = i;
	root_pause(paused);
	return 0;
}
