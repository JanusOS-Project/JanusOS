// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The page manager: every page built, an app's or a system page, on a list, and the stack of the
 * pages opened over an app's own. The page a stack starts from, under its first page, is whoever
 * built it; it is only shown and hidden here, never dropped. The top page goes back off the stack
 * by one slide, whoever asks: an edge swipe, a control's close="true" or pm_back(). An app's page
 * may have something of the system's in its box for a while, in place of its own content; the one
 * takes the other's place at once, and the box stays.
 */
#include "wm/page_manager.h"

#include "gui/gui.h"
#include "gui/preload.h"
#include "gui/measure.h"
#include "gui/crown.h"
#include "gui/still.h"
#include "resources/path.h"
#include "gui/transition.h"
#include "osal/osal.h"
#include "osal/log.h"
#include "wm/layer.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* What is in a page's box */
struct content {
	bool building;
	unsigned revision;
	/* An app's page: what the gui builds it from and keeps until the content is deleted */
	struct gui_app_page gp;
	lv_obj_t *obj;
};

struct pm_page {
	struct pm_page *next;
	size_t leases;
	/* One of the two, the other NULL */
	const struct apps_desc *app;
	const struct pm_sys_page *sys;
	/* An app's page: its name in the descriptor */
	const char *name;
	/* What the box has, and what is built to take its place, or NULL */
	struct content slots[2];
	struct content *shown, *other;
	lv_obj_t *host;
	/* The box of other, on the bench */
	lv_obj_t *side;
	/* On the stack: the page it was opened over */
	struct pm_page *below;
	const struct layer *origin;
	/* A close="true" on it while it was above no page has been logged */
	bool close_noted;
	/* That it does not open has been logged */
	bool told;
};

/*
 * Where the pages' boxes go: the size of the screen, and never scrolled. A slide puts the images
 * of two pages side by side beside the boxes, part of them past the edge; in an object that can
 * scroll, LVGL would then draw a scroll bar, and let it be scrolled.
 */
static lv_obj_t *s_stage;
/* Where a page is until all of it is built: a screen that is never shown. LVGL lays out the screen
 * shown before every frame, hidden objects too, and would do so with the page after each step */
static lv_obj_t *s_bench;
static struct pm_page *s_pages;
static struct pm_page *s_stack[CONFIG_JANUS_PM_DEPTH];
static size_t s_depth;
static bool s_init;
static struct pm_page *entering;
/*
 * The page being opened, until it slides in; or only prepared while a finger is on the widget that
 * asks for it, which s_finger is then. What makes the page ready is the same for both. A page that
 * was only prepared goes without a word, as no one has seen it.
 */
static struct pm_page *s_push;
static lv_obj_t *s_finger;
/* Why the last page that could not be had could not, for cannot_open() */
static const char *s_why;
/* How many of the stills its slide starts with are done with: the page's, and that of the one
 * under it (gui/still.h). They are drawn a band at a time, a fifth of the panel, some 4 ms on the
 * watch */
static unsigned int s_drawn;
#define BAND_ROWS 96

static struct tr_run *back(const struct gesture *g, void *user);

static const struct layer_rule s_app_rules[] = {
	{ GESTURE_RIGHT, GESTURE_EDGE_LEFT, back, NULL, "back", true },
};

/* What a crown press does while a page of the stack is on top; nobody's until set */
static bool (*s_press)(void);

/* What a page="..." on a system page is for */
static struct pm_destinations s_to;

/* A crown press on a nested page is the owner's; a turn is the page on top of the stack's, never
 * the one below it */
static bool app_input(const struct layer *layer, const struct wm_input *ev)
{
	(void)layer;
	if (ev->kind == WM_INPUT_CROWN_PRESS)
		return s_press && s_press();
	if (ev->kind == WM_INPUT_CROWN_TURN)
		return s_depth != 0 && pm_page_turn(s_stack[s_depth - 1], ev);
	return false;
}

static void expect_back(void);

static const struct layer s_app_layer = { .name = "app",
					  .rules = s_app_rules,
					  .nrules = 1,
					  .input = app_input,
					  .uncovered = expect_back };

static void cannot_open(const struct apps_desc *app, const char *name)
{
	LOG_ERR("pm: %s: cannot open page %s: %s", app != NULL ? app->name : "no app",
		name != NULL ? name : "without a name", s_why);
}

/*
 * A page asked for does not come, for the reason in s_why. Once per page, however often its owner
 * goes on to look; one that is only prepared for a finger goes without a word, as the click asks
 * for it again.
 */
static void tell_failed(struct pm_page *p)
{
	if (p->told || (p == s_push && s_finger != NULL))
		return;
	p->told = true;
	cannot_open(p->app, p->name);
}

/* One that could come, but by now it would cover something else than the page that asked for it */
static void tell_overtaken(const struct pm_page *p)
{
	LOG_INF("pm: %s: page %s does not open, the page under it is not in front any more",
		p->app->name, p->name);
}

/* The page obj is in, or NULL if it is in none of the pages built */
static struct pm_page *page_of(lv_obj_t *obj)
{
	for (; obj != NULL; obj = lv_obj_get_parent(obj)) {
		for (struct pm_page *p = s_pages; p != NULL; p = p->next) {
			if (p->host == obj)
				return p;
		}
	}
	return NULL;
}

/*
 * The end of a page opened over another, slid all the way in or not, whatever ends it: dropped,
 * and a system surface told of its own. Every page open_page() starts ends here, once; any other
 * page is dropped by whoever built it, and no one is told.
 */
static void drop_opened(struct pm_page *p)
{
	const struct apps_system *system = p->app->system;
	const char *name = p->name;

	pm_page_drop(p);
	if (system != NULL && system->page_closed != NULL)
		system->page_closed(name);
}

/* The page on top can go back, and the one below it comes in then: both are to be ready for it */
static void expect_back(void)
{
	lv_obj_t *pages[2];

	if (s_depth == 0)
		return;
	pages[0] = s_stack[s_depth - 1]->host;
	pages[1] = s_stack[s_depth - 1]->below->host;
	gui_still_pages(pages, 2);
}

/* The end of a page opening: on the stack if it slid all the way in */
static void pushed(void *user, bool completed)
{
	struct pm_page *p = user;

	entering = NULL;
	if (!completed) {
		drop_opened(p);
		return;
	}
	if (layer_top() != p->origin || (!s_depth && layer_push(&s_app_layer))) {
		if (layer_top() != p->origin) {
			tell_overtaken(p);
		} else {
			s_why = "no room for its layer";
			tell_failed(p);
		}
		pm_page_show(p->below);
		drop_opened(p);
		return;
	}
	s_stack[s_depth++] = p;
	expect_back();
}

/* A synchronous completion owns the page even when tr_start returns
 * NULL. Settle this one route before the next press chooses a layer. */
static void slide_in(struct pm_page *p)
{
	struct tr_run *run;
	entering = p;
	run = tr_start(p->host, p->below->host, TR_FROM_RIGHT, 0, pushed, p);
	if (entering == p) {
		if (run)
			gesture_finish_on_press(run);
		else {
			entering = NULL;
			s_why = "no slide to bring it in";
			tell_failed(p);
			drop_opened(p);
		}
	}
}

bool pm_open_pending(void)
{
	return s_push != NULL && s_finger == NULL;
}

/* The page is no longer the one to open: whoever calls has it, or has dropped it */
static struct pm_page *take_push(void)
{
	struct pm_page *p = s_push;

	s_push = NULL;
	s_finger = NULL;
	gui_cancel(&s_push);
	s_drawn = 0;
	return p;
}

static void abort_push(void)
{
	bool asked = pm_open_pending();
	struct pm_page *p = take_push();

	if (p && asked)
		drop_opened(p);
	else if (p)
		pm_page_drop(p);
}

/* Whether a page can still go over this one, the page on top, at rest and in sight */
static bool can_cover(const struct pm_page *from)
{
	return !lv_obj_is_hidden(from->host) && !tr_for(from->host) &&
	       (!s_depth || s_stack[s_depth - 1] == from);
}

/* Whether a finger that may still tap has only moved the page a little (struct gesture, trial): it
 * is back in its place, and in sight, for the tap */
static bool on_trial(const struct pm_page *p)
{
	return tr_for(p->host) && gesture_down() && !gesture_moved();
}

static void advance_push(void *unused);

/* The next step of the page to open, in a turn of its own */
static void schedule_push(void)
{
	if (gui_schedule(advance_push, &s_push, true)) {
		s_why = "no memory";
		tell_failed(s_push);
		abort_push();
	}
}

/*
 * One step of the page to open: its files, its objects, a band of the stills of the page and of
 * the one under it, and the slide once it is asked for. While the pictures of a slide before still
 * move, they have the page under it already. A finger that moves on takes the row's pressed state
 * with it: what is left would only hold up what follows the finger.
 */
static void advance_push(void *unused)
{
	struct pm_page *p = s_push;
	int result;

	(void)unused;
	if (layer_top() != p->origin || !(can_cover(p->below) || on_trial(p->below)) ||
	    (s_finger && !lv_obj_has_state(s_finger, LV_STATE_PRESSED))) {
		if (!s_finger)
			tell_overtaken(p);
		abort_push();
		return;
	}
	if (p->shown->building) {
		result = pm_page_continue(p);
		if (result < 0) {
			abort_push();
			return;
		}
	} else if (s_drawn == 0 || (s_drawn == 1 && !tr_busy())) {
		/* One that there is no room for the slide draws itself, as far as it can */
		if (gui_still_step(s_drawn ? p->below->host : p->host, BAND_ROWS) != 0)
			s_drawn++;
	} else if (s_finger) {
		/* Ready: the finger's turn */
		return;
	} else {
		(void)take_push();
		slide_in(p);
		return;
	}
	schedule_push();
}

static struct pm_page *request(const struct apps_desc *app, const char *page, const char *instead);

/* Have the app's page of that name built to go over the page obj is in, for a finger on obj or,
 * with NULL, because it is asked for */
static void begin_push(struct pm_page *from, const char *name, lv_obj_t *finger)
{
	struct pm_page *p = request(from->app, name, NULL);

	if (!p) {
		if (!finger)
			cannot_open(from->app, name);
		return;
	}
	p->below = from;
	p->origin = layer_top();
	s_push = p;
	s_finger = finger;
	schedule_push();
}

/* A finger is on a widget with a page: the page is prepared until the finger lets go, with a
 * click that asks for it or, name NULL, without */
static void press_page(lv_obj_t *obj, const char *name)
{
	struct pm_page *from;

	from = page_of(obj);
	if (from && from->sys) {
		if (s_to.expect)
			s_to.expect(name);
		return;
	}
	if (name == NULL) {
		if (s_finger == obj)
			abort_push();
		return;
	}
	if (s_finger)
		abort_push();
	if (!layer_modal() && !s_push && from && from->app && can_cover(from) &&
	    s_depth < CONFIG_JANUS_PM_DEPTH)
		begin_push(from, name, obj);
}

/* A page's <page_open>: the app's page of that name slides in over it. A system page has no app,
 * and so no pages of its own to open: what it names is a destination */
static void open_page(lv_obj_t *obj, const char *name)
{
	struct pm_page *from = page_of(obj);

	if (from && from->sys && s_to.open && s_to.open(name) != 0)
		LOG_WRN("pm: %s: cannot open %s", from->sys->name, name);
	if (layer_modal() || pm_open_pending() || !from || !from->app || !can_cover(from))
		return;
	if (s_push) {
		/* As far as the finger's page has got by now, it is the one */
		if (s_finger == obj && s_push->below == from && !strcmp(s_push->name, name)) {
			s_finger = NULL;
			schedule_push();
			return;
		}
		abort_push();
	}
	if (s_depth == CONFIG_JANUS_PM_DEPTH) {
		LOG_INF("pm: %s: %d pages open already", from->app->name, CONFIG_JANUS_PM_DEPTH);
		return;
	}
	begin_push(from, name, NULL);
}

/* The end of going back: the top page is gone if it slid all the way out */
static void popped(void *user, bool completed)
{
	struct pm_page *p = user;

	if (!completed || !s_depth || s_stack[s_depth - 1] != p)
		return;
	s_stack[--s_depth] = NULL;
	drop_opened(p);
	/* Without a page opened, whoever is under them says what a finger can move now */
	if (s_depth == 0)
		layer_remove(&s_app_layer);
	else
		expect_back();
}

void pm_set_press(bool (*press)(void))
{
	s_press = press;
}

void pm_set_destinations(struct pm_destinations to)
{
	s_to = to;
}

/* What the logs call a page: an app's page by its file, a system page by its name */
static const char *name_of(const struct pm_page *p)
{
	return p->sys != NULL ? p->sys->name : p->shown->gp.path;
}

/*
 * The slide back off the top page of a stack that has one: the page below comes in from the left,
 * and popped() drops the top page if it slides all the way. Pictures of the two move, as in
 * slide_in(): a page may take longer to draw than a frame lasts. TR_DRAG for the edge swipe, which
 * the finger moves; 0 for close and pm_back(), which slide by themselves.
 */
static struct tr_run *slide_back(unsigned int flags)
{
	struct pm_page *top = s_stack[s_depth - 1];

	return tr_start(top->below->host, top->host, TR_FROM_LEFT, flags, popped, top);
}

static struct tr_run *back(const struct gesture *g, void *user)
{
	(void)g;
	(void)user;
	return s_depth != 0 ? slide_back(TR_DRAG) : NULL;
}

int pm_back(void)
{
	size_t depth = s_depth;
	struct pm_page *top;
	struct tr_run *run;

	if (depth == 0)
		return -1;
	top = s_stack[depth - 1];
	/* A slide of either page, the top page's push, a swipe or a close, is left to end as it
	 * goes: one more would end it at once and slide another page */
	if (tr_for(top->host) || tr_for(top->below->host))
		return -1;
	LOG_INF("pm: close %s", name_of(top));
	run = slide_back(0);
	/* A press during the slide finishes it first, as one during a push does */
	if (run)
		gesture_finish_on_press(run);
	/* A slide that took no time has dropped the page already */
	return run != NULL || s_depth < depth ? 0 : -1;
}

/* Whether it is the app's page of that name */
static bool is_named(const struct pm_page *p, const char *name)
{
	return p != NULL && p->name != NULL && !strcmp(p->name, name);
}

int pm_close(const char *name)
{
	struct pm_page *top;

	if (is_named(s_push, name)) {
		abort_push();
		return 0;
	}
	if (is_named(entering, name))
		tr_finish(tr_for(entering->host));
	top = s_depth ? s_stack[s_depth - 1] : NULL;
	if (!is_named(top, name))
		return -1;
	/* It may be on its way out already */
	tr_finish(tr_for(top->host));
	if (s_depth == 0 || s_stack[s_depth - 1] != top)
		return 0;
	return pm_back();
}

/*
 * A control's close="true", after its actions are published (gui_on_page_close()): its page goes
 * as pm_back() takes it, when it is the page on top of the stack. A page above no other, the page
 * a stack starts from or a system page, stays, and its first close is logged, once per page built;
 * a control in no page the page manager holds, as in an overlay on the top layer, once per boot.
 * A page of the stack under the top one, or one still sliding in, is hidden or about to be on top,
 * and stays without a word.
 */
static void close_page(lv_obj_t *obj)
{
	static bool outside_noted;
	struct pm_page *p = page_of(obj);
	bool *noted = p != NULL ? &p->close_noted : &outside_noted;

	if (p != NULL && s_depth != 0 && p == s_stack[s_depth - 1]) {
		(void)pm_back();
		return;
	}
	if (p != NULL && p == entering)
		return;
	for (size_t i = 0; p != NULL && i < s_depth; i++) {
		if (s_stack[i] == p)
			return;
	}
	if (!*noted) {
		*noted = true;
		LOG_WRN("pm: %s: close on a page above no other, ignored",
			p != NULL ? name_of(p) : "a control in no page");
	}
}

int pm_init(void)
{
	if (s_init)
		return -1;
	s_stage = lv_obj_create(lv_screen_active());
	if (s_stage == NULL)
		return -1;
	s_bench = lv_obj_create(NULL);
	if (s_bench == NULL) {
		lv_obj_delete(s_stage);
		s_stage = NULL;
		return -1;
	}
	lv_obj_remove_style_all(s_stage);
	lv_obj_set_size(s_stage, LV_PCT(100), LV_PCT(100));
	lv_obj_set_scrollable(s_stage, false);
	s_init = true;
	layer_set_screen(lv_obj_get_screen(s_stage));
	gui_on_page_open(open_page);
	gui_on_page_press(press_page);
	gui_on_page_close(close_page);
	return 0;
}

/* A new page's box, hidden; opaque, so that a transition's image of it needs no alpha */
static lv_obj_t *box(lv_obj_t *parent)
{
	lv_obj_t *host = lv_obj_create(parent);

	if (!host)
		return NULL;
	lv_obj_remove_style_all(host);
	lv_obj_set_size(host, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(host, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(host, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(host, false);
	lv_obj_set_hidden(host, true);
	return host;
}

/* The app's page itself, or with instead, a file of the system's, something without any of the
 * app's topics and events */
static bool fill(struct content *c, const struct apps_desc *app, const char *page,
		 const char *instead)
{
	const struct apps_page *ap = apps_page_find(app, page);

	if (ap == NULL)
		return false;
	*c = (struct content){ .gp = { .path = instead, .app = app->name } };
	if (instead == NULL)
		c->gp = (struct gui_app_page){
			.path = ap->path,
			.app = app->name,
			.topics = app->topics,
			.ntopics = app->ntopics,
			.events = app->events,
		};
	return true;
}

/* A page without a box as yet, on no list; NULL, and s_why, if it cannot be */
static struct pm_page *new_page(const struct apps_desc *app, const char *page, const char *instead)
{
	struct pm_page *p;

	s_why = "no stage";
	if (s_stage == NULL)
		return NULL;
	s_why = "no memory";
	p = osal_malloc(sizeof(*p));
	if (p == NULL)
		return NULL;
	*p = (struct pm_page){ .app = app };
	p->shown = &p->slots[0];
	if (!fill(p->shown, app, page, instead)) {
		s_why = "no such page";
		osal_free(p);
		return NULL;
	}
	p->name = apps_page_find(app, page)->name;
	return p;
}

/* Have its files read: as gui_preload(), and s_why if they cannot be */
static int read_files(struct content *c)
{
	int rc = gui_preload(c, c->gp.path);

	if (rc == GUI_LOAD_FAILED) {
		/* Without a slot there is no request, and none that failed */
		s_why = gui_preload_error(c, NULL);
		if (s_why == NULL)
			s_why = "no free staging slot";
	}
	return rc;
}

/* The first step of building it: false if it cannot be */
static bool begin(struct content *c)
{
	c->building = true;
	c->revision = resource_revision();
	return read_files(c) != GUI_LOAD_FAILED;
}

/* The next one, in a box of its own on the bench: 1 once it is complete; s_why goes with -1 */
static int advance(struct content *c, lv_obj_t **host)
{
	int rc;

	s_why = "the resources have changed meanwhile";
	if (c->revision != resource_revision())
		return -1;
	if (!*host) {
		rc = read_files(c);
		if (rc != GUI_READY)
			return rc;
		s_why = "no memory";
		*host = box(s_bench);
		if (!*host)
			return -1;
	}
	if (!c->obj) {
		s_why = "it does not build";
		rc = gui_page_step(*host, &c->gp, &c->obj);
		return rc < 0 ? -1 : 0;
	}
	return 1;
}

/* It goes, complete or not */
static void empty(struct content *c)
{
	if (c->building && !c->obj)
		gui_page_cancel(&c->gp);
	gui_page_delete(c->obj, &c->gp);
	gui_preload_release(c);
	*c = (struct content){ 0 };
}

/* pm_held_request(), and whoever calls logs that there is none */
static struct pm_page *request(const struct apps_desc *app, const char *page, const char *instead)
{
	struct pm_page *p = new_page(app, page, instead);

	if (!p)
		return NULL;
	p->next = s_pages;
	s_pages = p;
	if (!begin(p->shown)) {
		pm_page_drop(p);
		return NULL;
	}
	return p;
}

struct pm_page *pm_held_request(const struct apps_desc *app, const char *page, const char *instead)
{
	struct pm_page *p = request(app, page, instead);

	if (!p)
		cannot_open(app, page);
	return p;
}

struct pm_page *pm_page_request(const struct apps_desc *app, const char *page)
{
	return pm_held_request(app, page, NULL);
}

int pm_page_continue(struct pm_page *p)
{
	int rc;

	if (!p || !p->shown->building)
		return -1;
	rc = advance(p->shown, &p->host);
	if (rc < 0)
		tell_failed(p);
	if (rc != 1)
		return rc;
	lv_obj_set_parent(p->host, s_stage);
	if (lv_obj_get_parent(p->host) != s_stage) {
		s_why = "no memory";
		tell_failed(p);
		return -1;
	}
	gui_layout(p->host);
	p->shown->building = false;
	return 1;
}

struct pm_page *pm_held_build(const struct apps_desc *app, const char *page, const char *instead)
{
	struct pm_page *p = new_page(app, page, instead);

	if (!p)
		return NULL;
	p->host = box(s_stage);
	if (!p->host) {
		osal_free(p);
		return NULL;
	}
	p->shown->obj = gui_page_create(p->host, &p->shown->gp);
	if (p->shown->obj == NULL) {
		lv_obj_delete(p->host);
		osal_free(p);
		return NULL;
	}
	p->next = s_pages;
	s_pages = p;
	return p;
}

struct pm_page *pm_page_build(const struct apps_desc *app, const char *page)
{
	return pm_held_build(app, page, NULL);
}

/* ---------------------------------------------------------------- another content for a box */

int pm_swap_request(struct pm_page *p, const char *instead)
{
	struct content *c;

	if (!p || !p->app || p->shown->building || p->other)
		return -1;
	c = p->shown == &p->slots[0] ? &p->slots[1] : &p->slots[0];
	if (!fill(c, p->app, p->name, instead))
		return -1;
	p->other = c;
	if (!begin(c)) {
		pm_swap_cancel(p);
		return -1;
	}
	return 0;
}

/* Laid out on the bench too: in the box there is only its place left to find */
int pm_swap_continue(struct pm_page *p)
{
	int rc;

	if (!p || !p->other)
		return -1;
	if (!p->other->building)
		return 1;
	rc = advance(p->other, &p->side);
	if (rc != 1)
		return rc;
	gui_layout(p->side);
	p->other->building = false;
	return 1;
}

lv_obj_t *pm_swap_view(const struct pm_page *p)
{
	return p != NULL && p->other != NULL && !p->other->building ? p->other->obj : NULL;
}

int pm_swap_take(struct pm_page *p)
{
	struct content *old;

	if (pm_swap_view(p) == NULL)
		return -1;
	old = p->shown;
	lv_obj_set_parent(p->other->obj, p->host);
	if (lv_obj_get_parent(p->other->obj) != p->host)
		return -1;
	p->shown = p->other;
	p->other = NULL;
	lv_obj_delete(p->side);
	p->side = NULL;
	empty(old);
	gui_layout(p->host);
	return 0;
}

void pm_swap_cancel(struct pm_page *p)
{
	if (p == NULL || p->other == NULL)
		return;
	empty(p->other);
	p->other = NULL;
	if (p->side)
		lv_obj_delete(p->side);
	p->side = NULL;
}

/* ---------------------------------------------------------------- the pages built */

/*
 * One at a time, as an app's page is: whoever made it for the root is to have dropped it before
 * building it again
 */
struct pm_page *pm_sys_page_build(const struct pm_sys_page *sp)
{
	struct pm_page *p;

	if (sp == NULL || sp->create == NULL || s_stage == NULL)
		return NULL;
	for (p = s_pages; p != NULL; p = p->next) {
		if (p->sys == sp) {
			LOG_INF("pm: %s is built already", sp->name);
			return NULL;
		}
	}
	p = osal_malloc(sizeof(*p));
	if (p == NULL)
		return NULL;
	*p = (struct pm_page){ .sys = sp };
	p->shown = &p->slots[0];
	p->host = box(s_stage);
	if (!p->host) {
		osal_free(p);
		return NULL;
	}
	/* Whatever a create() that failed made in the box goes with it */
	p->shown->obj = sp->create(p->host);
	if (p->shown->obj == NULL) {
		lv_obj_delete(p->host);
		osal_free(p);
		return NULL;
	}
	p->next = s_pages;
	s_pages = p;
	return p;
}

void pm_page_drop(struct pm_page *p)
{
	struct pm_page **link = &s_pages;

	if (p == NULL)
		return;
	while (*link != NULL && *link != p)
		link = &(*link)->next;
	if (*link == NULL)
		return;
	if (p->leases) {
		p->leases--;
		return;
	}
	*link = p->next;
	if (s_push && s_push->below == p)
		abort_push();
	pm_swap_cancel(p);
	if (p->sys == NULL)
		empty(p->shown);
	else if (p->sys->destroy != NULL)
		p->sys->destroy(p->shown->obj);
	if (p->host)
		lv_obj_delete(p->host);
	osal_free(p);
}

lv_obj_t *pm_page_host(const struct pm_page *p)
{
	return p != NULL ? p->host : NULL;
}

void pm_page_show(struct pm_page *p)
{
	if (p != NULL)
		lv_obj_set_hidden(p->host, false);
}

bool pm_page_turn(const struct pm_page *p, const struct wm_input *ev)
{
	if (p == NULL || p->shown->obj == NULL || ev == NULL)
		return false;
	/* A system page decides for itself; an app's page has the loader's crown targets */
	if (p->sys != NULL)
		return p->sys->turn != NULL && p->sys->turn(p->shown->obj, ev);
	return gui_crown_turn(p->shown->obj, ev->steps, ev->phases);
}

bool pm_page_stale(const struct pm_page *p)
{
	return p != NULL && p->sys == NULL && !gui_page_current(&p->shown->gp);
}

size_t pm_depth(void)
{
	return s_depth;
}

struct pm_page *pm_acquire(const struct apps_desc *app, const char *path)
{
	for (struct pm_page *p = s_pages; p; p = p->next)
		if (!p->shown->building && path && p->app && p->app == app &&
		    !strcmp(p->shown->gp.path, path)) {
			p->leases++;
			return p;
		}
	return NULL;
}

lv_obj_t *pm_settle(void)
{
	abort_push();
	if (entering)
		tr_finish(tr_for(entering->host));
	if (s_depth)
		tr_finish(tr_for(s_stack[s_depth - 1]->host));
	return s_depth ? s_stack[s_depth - 1]->host : NULL;
}

void pm_unwind(void)
{
	abort_push();
	if (entering)
		tr_finish(tr_for(entering->host));
	while (s_depth) {
		struct pm_page *p = s_stack[s_depth - 1];
		tr_finish(tr_for(p->host));
		if (!s_depth || p != s_stack[s_depth - 1])
			continue;
		s_depth--;

		pm_page_show(p->below);
		drop_opened(p);
	}
	layer_remove(&s_app_layer);
}
