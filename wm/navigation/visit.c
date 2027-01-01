// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A visit: a destination opened from the root's page and left to it, beside the menu. It is a
 * launch like the menu's (navigation.c), and moves as a page that is opened over another: in from
 * the right, and back by a finger from the left edge or by the crown.
 *
 * The finger that may tap has the page built. The tap starts the destination, before there is
 * anything to see of it: what it shows at first is in the picture that slides in. Until then all
 * motions stand still, as that of what was tapped, which would have each step wait for a frame.
 */
#include "visit.h"

#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/still.h"
#include "gui/transition.h"
#include "osal/log.h"
#include "wm/page_manager.h"
#include "wm/root.h"

#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* A band of a still in a step, as with the pages opened over others (pm.c) */
#define BAND_ROWS 96

static struct {
	nav_token_t token;
	/* The layer it is asked for on */
	const struct layer *origin;
	/* It has been tapped, it is started, it is in sight */
	bool asked, started, shown;
	/* How many of the two stills of its slide are done with */
	unsigned int drawn;
	/* The end of the slide has been told */
	bool ended;
} s_visit;

static struct tr_run *drag_back(const struct gesture *g, void *user);
static void alone(void);

static const struct layer_rule rules[] = {
	{ GESTURE_RIGHT, GESTURE_EDGE_LEFT, drag_back, NULL, "back", true },
};

static const struct layer visited = {
	.name = "visited", .rules = rules, .nrules = 1, .input = launch_input, .uncovered = alone
};

static lv_obj_t *below(void)
{
	return root_host(root_index());
}

/* Without a page over its own it can go back, and what is under it comes in then */
static void alone(void)
{
	lv_obj_t *pages[2] = { nav_host(s_visit.token), below() };

	if (s_visit.shown && pages[0] != NULL && pages[1] != NULL)
		gui_still_pages(pages, 2);
}

static void forget(void)
{
	gui_cancel(&s_visit);
	if (s_visit.asked && !s_visit.shown)
		gui_motion_hold(false);
	s_visit.token = 0;
	s_visit.asked = s_visit.started = s_visit.shown = false;
}

static void leave(void)
{
	nav_token_t token = s_visit.token;

	forget();
	if (nav_leave(token) != 0)
		LOG_ERR("nav: cannot leave the visit");
}

void visit_end(void)
{
	if (s_visit.shown)
		tr_finish(tr_for(below()));
	if (s_visit.started) {
		leave();
	} else if (s_visit.token != 0) {
		nav_cancel(s_visit.token);
		forget();
	}
}

bool visit_expected(void)
{
	return s_visit.token != 0 && !s_visit.asked;
}

/* The end of the slide in. One that did not go all the way leaves nothing behind */
static void arrived(void *user, bool completed)
{
	(void)user;
	s_visit.ended = true;
	if (completed)
		alone();
	else
		leave();
}

/* Also without a slide: the page is there at once then */
static void slide_in(void)
{
	lv_obj_t *page = nav_host(s_visit.token), *base = below();
	struct tr_run *run;

	gui_motion_hold(false);
	s_visit.shown = true;
	s_visit.ended = false;
	run = tr_start(page, base, TR_FROM_RIGHT, 0, arrived, NULL);
	if (run != NULL) {
		gesture_finish_on_press(run);
	} else if (!s_visit.ended) {
		lv_obj_set_hidden(page, false);
		lv_obj_set_hidden(base, true);
	}
}

/* The destination runs and has its layer, but what is seen is still the root's page. Neither is
 * touched: LVGL would draw the whole screen again, and the page's still would be drawn anew */
static bool start(void)
{
	if (launch_commit(s_visit.token, &visited) != 0)
		return false;
	s_visit.started = true;
	s_visit.origin = &visited;
	return true;
}

/* A finger that may still tap has only moved the page a little: it is in its place for the tap */
static bool on_trial(void)
{
	return visit_expected() && gesture_down() && !gesture_moved();
}

/* One step on the way: a part of the page, its start, a band of a still, and the slide. Prepared
 * for a finger it goes as far as the page and waits */
static void advance(void *unused)
{
	int rc = 1;

	(void)unused;
	if (layer_top() != s_visit.origin || (tr_for(below()) != NULL && !on_trial())) {
		visit_end();
		return;
	}
	if (!s_visit.started) {
		rc = nav_continue(s_visit.token);
		if (rc == 1 && !s_visit.asked)
			return;
		if (rc < 0 || (rc == 1 && !start())) {
			LOG_ERR("nav: cannot open what was asked for");
			visit_end();
			return;
		}
	} else if (s_visit.drawn < 2) {
		/* One that there is no room for is drawn by the slide, as far as it can */
		if (gui_still_step(s_visit.drawn ? below() : nav_host(s_visit.token), BAND_ROWS))
			s_visit.drawn++;
	} else {
		slide_in();
		return;
	}
	if (gui_schedule(advance, &s_visit, true) != 0)
		visit_end();
}

static bool begin(const char *name)
{
	nav_token_t token = nav_predict(name);

	/* A page of the strip's that is there already has nowhere to come from */
	if (token != 0 && nav_host(token) == below()) {
		nav_cancel(token);
		token = 0;
	}
	if (token == 0)
		return false;
	s_visit.token = token;
	s_visit.origin = layer_top();
	s_visit.drawn = 0;
	if (gui_schedule(advance, &s_visit, true) != 0) {
		visit_end();
		return false;
	}
	return true;
}

void nav_visit_expect(const char *name)
{
	if (visit_expected())
		visit_end();
	/* The menu has its own way in, and is not left for another one */
	if (name != NULL && !nav_busy() && !nav_menu_entered() && !layer_modal())
		(void)begin(name);
}

int nav_visit(const char *name)
{
	if (name == NULL)
		return -1;
	if (!visit_expected() || strcmp(launch_name(), name) != 0) {
		nav_visit_expect(name);
		if (!visit_expected())
			return -1;
	}
	s_visit.asked = true;
	gui_motion_hold(true);
	if (gui_schedule(advance, &s_visit, true) != 0) {
		visit_end();
		return -1;
	}
	return 0;
}

/* ---------------------------------------------------------------- the way back */

static void left(void *user, bool completed)
{
	(void)user;
	if (completed)
		leave();
}

/* From the page on top, also one opened over the destination's own */
static struct tr_run *slide_back(unsigned int flags)
{
	lv_obj_t *page = nav_capture_host(s_visit.token);

	return page != NULL ? tr_start(below(), page, TR_FROM_LEFT, flags, left, NULL) : NULL;
}

static struct tr_run *drag_back(const struct gesture *g, void *user)
{
	(void)g;
	(void)user;
	return s_visit.shown ? slide_back(TR_DRAG) : NULL;
}

bool visit_back(void)
{
	struct tr_run *run;

	if (!s_visit.started)
		return false;
	if (!s_visit.shown) {
		visit_end();
		return true;
	}
	/* A slide goes where it was going: in, and from there back, or back already */
	tr_finish(tr_for(below()));
	if (!s_visit.started || !nav_on_top(s_visit.token))
		return true;
	run = slide_back(0);
	if (run != NULL)
		gesture_finish_on_press(run);
	else if (s_visit.started)
		leave();
	return true;
}
