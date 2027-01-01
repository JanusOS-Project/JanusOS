// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Track navigation requests and visible content independently of app lifetime. A launched
 * destination that has to wait for the connected phone stays the launch it is: only its box has a
 * line of the system's meanwhile, and the app manager holds it (need/need.h).
 */
#include "wm/navigation.h"

#include "gui/gui.h"
#include "gui/still.h"
#include "gui/text.h"
#include "gui/transition.h"
#include "osal/log.h"
#include "wm/app_manager.h"
#include "wm/layer.h"
#include "wm/page_manager.h"
#include "wm/root.h"
#include "wm/face.h"
#include "../need/need.h"
#include "visit.h"
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

struct launch {
	nav_token_t token;
	const struct am_app *target;
	const struct am_app *previous;
	struct pm_page *page;
	bool borrowed;
	lv_obj_t *covered;
	/* What it is committed under */
	const struct layer *layer;
	bool hidden;
	bool committed;
	bool ready;
	/* The box has the line for the user, and not the app's page */
	bool waits;
	/* The other one of the two is being built, and there: it takes the box next */
	bool changing, changed;
	/* It cannot be: the launch is over */
	bool failed;
};

static nav_token_t s_generation;
static struct launch s_launch;

/* The page that nav_ahead() builds for a launch to come, and has as long as there is one */
static struct {
	const struct apps_desc *app;
	struct pm_page *page;
	bool ready;
} s_ahead;

/* A crown press on a launched app returns to where it was opened; a turn is its page's. */
bool launch_input(const struct layer *layer, const struct wm_input *ev)
{
	(void)layer;
	if (ev->kind == WM_INPUT_CROWN_PRESS)
		return nav_menu_back();
	if (ev->kind == WM_INPUT_CROWN_TURN)
		return pm_page_turn(s_launch.page, ev);
	return false;
}

/* No finger moves a launched app's own page: nothing is kept ready while it is alone */
static void launched_alone(void)
{
	gui_still_pages(NULL, 0);
}

static const struct layer launched = { .name = "launched",
				       .input = launch_input,
				       .uncovered = launched_alone };

bool nav_busy(void)
{
	return s_launch.token != 0;
}

/* A page that is only being prepared, for a finger that may tap, does not hold the strip: the same
 * finger may swipe it */
static bool blocked(void)
{
	return nav_busy() && !visit_expected();
}

static struct root_view build(const struct root_entry *place)
{
	const struct apps_desc *app = apps_lookup(place->app);
	const struct apps_page *entry = apps_resolve(app, 1);
	struct pm_page *page = entry ? pm_page_build(app, entry->name) :
				       pm_sys_page_build(place->sys);

	return (struct root_view){ pm_page_host(page), page };
}

static int advance(const struct root_entry *place, struct root_view *view)
{
	const struct apps_desc *app = apps_lookup(place->app);
	const struct apps_page *entry = apps_resolve(app, 1);
	int rc;
	if (!entry) {
		*view = build(place);
		return view->host ? 1 : -1;
	}
	if (!view->handle)
		view->handle = pm_page_request(app, entry->name);
	rc = pm_page_continue(view->handle);
	if (rc == 1)
		view->host = pm_page_host(view->handle);
	return rc;
}

static void drop(struct root_view view)
{
	pm_page_drop(view.handle);
}

static int activate(const struct root_entry *place)
{
	const struct apps_desc *app = apps_lookup(place->app);

	/* A separate preview page is passive. Sharing the home page is interactive. */
	if (!app || apps_resolve(app, 1) != apps_resolve(app, 0))
		return am_activate(NULL);
	return am_activate(am_find(app->name));
}

static int hold(const struct root_entry *place)
{
	return place->sys && place->sys->hold ? place->sys->hold() : -1;
}

/* A crown turn on the root is the middle cell's page's: the handle build() gave its view */
static bool turn(struct root_view view, const struct wm_input *ev)
{
	return pm_page_turn(view.handle, ev);
}

static bool stale(struct root_view view)
{
	return pm_page_stale(view.handle);
}

static const struct nav_rise_ops *s_rise;

void nav_rise_register(const struct nav_rise_ops *ops)
{
	s_rise = ops;
}

static bool near(const struct root_entry *place, bool down)
{
	if (!s_rise || (down && place->sys != &face_page))
		return false;
	s_rise->ready(down);
	return true;
}

static struct tr_run *rise(const struct root_entry *place, const struct gesture *g)
{
	return s_rise && place->sys == &face_page ? s_rise->begin(g) : NULL;
}

static void on_language(lv_observer_t *observer, lv_subject_t *subject)
{
	(void)observer;
	(void)subject;
	root_refresh();
}

static void hold_hint(bool active)
{
	const struct layer *top = layer_top();
	picker_hint(active && top && !strcmp(top->name, "root") &&
		    root_sys(root_index()) == &face_page && !nav_busy());
}

int nav_start(const struct root_entry *strip, size_t count, size_t center)
{
	static const struct root_ops ops = { build,	    drop, activate, hold, blocked, advance,
					     nav_menu_open, turn, stale,    near, rise };
	lv_subject_t *changes = gui_language_changes();

	if (!strip || center >= count)
		return -1;
	for (size_t i = 0; i < count; i++) {
		if (!!strip[i].app == !!strip[i].sys)
			return -1;
		if (strip[i].app && !apps_resolve(apps_lookup(strip[i].app), 1))
			return -1;
	}
	if (root_attach(strip, count, center, &ops))
		return -1;
	/* The strip's pages stay for good: another language's fonts take building them again */
	if (!changes || !lv_subject_add_observer(changes, on_language, NULL))
		LOG_ERR("root: no memory to follow the language, pages keep their fonts");
	gesture_hold_hint(hold_hint);
	/* A nested page's crown press is the menu's back, as a launched app's is. */
	pm_set_press(nav_menu_back);
	pm_set_destinations((struct pm_destinations){ nav_visit_expect, nav_visit });
	return 0;
}

static const struct am_app *s_before_menu;
static bool s_menu;

int nav_menu_enter(void)
{
	lv_obj_t *host = root_host(root_index());

	visit_end();
	tr_finish(tr_for(host));
	host = root_host(root_index());
	if (!host || nav_busy() || s_menu || tr_for(host))
		return -1;
	s_before_menu = am_foreground();
	if (am_activate(NULL))
		return -1;
	pm_unwind();
	/* The launcher covers the root only once its reveal turns opaque. */
	root_pause(true);
	gui_still_cover(host, true);
	s_menu = true;
	return 0;
}

void nav_menu_expose(bool show)
{
	lv_obj_t *host = root_host(root_index());
	if (!s_menu || nav_busy() || !host)
		return;
	if (show)
		lv_obj_set_hidden(host, false);
	else
		lv_obj_set_hidden(host, true);
}

int nav_menu_exit(void)
{
	lv_obj_t *host = root_host(root_index());

	if (!s_menu || nav_busy() || am_activate(s_before_menu))
		return -1;
	lv_obj_set_hidden(host, false);
	gui_still_cover(host, false);
	s_before_menu = NULL;
	s_menu = false;
	root_pause(false);
	return 0;
}

/* The menu's ops, for the layers that route a crown press to it */
static const struct nav_menu_ops *s_menu_ops;

void nav_menu_register(const struct nav_menu_ops *ops)
{
	s_menu_ops = ops;
}

bool nav_menu_open(void)
{
	return s_menu_ops && s_menu_ops->open && s_menu_ops->open();
}

bool nav_menu_back(void)
{
	return visit_back() || (s_menu_ops && s_menu_ops->back && s_menu_ops->back());
}

int nav_menu_launch(const char *name)
{
	return s_menu_ops && s_menu_ops->launch ? s_menu_ops->launch(name) : -1;
}

/* The app's own page is built next, for a launch: a surface says what is to be in it. The pictures
 * of the launch are of that page, and it is entered only at their end */
static void tell(const struct apps_desc *app)
{
	if (app->system && app->system->prepare)
		app->system->prepare();
}

void nav_ahead_end(void)
{
	pm_page_drop(s_ahead.page);
	s_ahead.page = NULL;
	s_ahead.app = NULL;
	s_ahead.ready = false;
}

int nav_ahead(const char *name)
{
	const struct apps_desc *d = apps_lookup(name);
	const struct apps_page *home = apps_resolve(d, 0);
	int rc;

	if (s_ahead.page && (s_ahead.app != d || (s_ahead.ready && pm_page_stale(s_ahead.page))))
		nav_ahead_end();
	if (!home || !am_find(name))
		return -1;
	/* It is there, or a line of the system's is to be there first */
	if (s_ahead.ready || (s_launch.committed && am_desc(s_launch.target) == d) ||
	    need_waits(d, false))
		return 1;
	if (!s_ahead.page) {
		tell(d);
		s_ahead.app = d;
		s_ahead.page = pm_acquire(d, home->path);
		s_ahead.ready = s_ahead.page && !pm_page_stale(s_ahead.page);
		if (s_ahead.ready)
			return 1;
		pm_page_drop(s_ahead.page);
		s_ahead.page = pm_page_request(d, home->name);
	}
	rc = s_ahead.page ? pm_page_continue(s_ahead.page) : -1;
	s_ahead.ready = rc == 1;
	if (rc < 0)
		nav_ahead_end();
	return rc;
}

static nav_token_t reserve(const char *name, bool async)
{
	const struct apps_desc *d = apps_lookup(name);
	const struct apps_page *home = apps_resolve(d, 0);
	struct launch r = { .target = am_find(name), .previous = am_foreground() };
	const char *instead = need_waits(d, false) ? NEED_XML : NULL;

	if (nav_busy() || !r.target || !home || pm_depth() || tr_for(root_host(root_index())))
		return 0;
	r.waits = instead != NULL;
	/* That of nav_ahead() has been told, and built since */
	if (!r.waits && !(s_ahead.ready && s_ahead.app == d))
		tell(d);
	r.page = r.waits ? NULL : pm_acquire(d, home->path);
	/* A page of the language before stays the strip's: the launch builds its own */
	if (pm_page_stale(r.page)) {
		pm_page_drop(r.page);
		r.page = NULL;
	}
	r.borrowed = r.page != NULL;
	if (!r.page)
		r.page = async ? pm_held_request(d, home->name, instead) :
				 pm_held_build(d, home->name, instead);
	if (!r.page)
		return 0;
	if (r.waits && !async && need_fill(pm_page_host(r.page), d)) {
		pm_page_drop(r.page);
		return 0;
	}
	r.ready = r.borrowed || !async;
	r.hidden = !r.ready || lv_obj_is_hidden(pm_page_host(r.page));
	if (!++s_generation)
		++s_generation;
	r.token = s_generation;
	if (async && !r.waits)
		am_hint(r.target);
	s_launch = r;
	return r.token;
}

nav_token_t nav_prepare(const char *name)
{
	return reserve(name, false);
}

nav_token_t nav_predict(const char *name)
{
	return reserve(name, true);
}

int nav_continue(nav_token_t token)
{
	int rc;
	if (!token || token != s_launch.token || s_launch.committed)
		return -1;
	if (!s_launch.ready) {
		rc = pm_page_continue(s_launch.page);
		if (rc != 1)
			return rc;
		if (s_launch.waits &&
		    need_fill(pm_page_host(s_launch.page), am_desc(s_launch.target)))
			return -1;
		s_launch.ready = true;
	}
	if (!s_launch.waits)
		return am_prepare(s_launch.target);
	/* Nothing of it is to run: there is only its title to wait for, for the picture of it */
	return gui_text_settled(pm_page_host(s_launch.page));
}

lv_obj_t *nav_host(nav_token_t token)
{
	return token && token == s_launch.token && s_launch.ready ? pm_page_host(s_launch.page) :
								    NULL;
}

const char *launch_name(void)
{
	return nav_busy() ? am_desc(s_launch.target)->name : NULL;
}

bool nav_on_top(nav_token_t token)
{
	const struct layer *top = layer_top();
	return nav_host(token) && s_launch.committed && top &&
	       (top == s_launch.layer || !strcmp(top->name, "app"));
}

lv_obj_t *nav_resident_host(const char *name)
{
	const struct apps_desc *d = apps_lookup(name);
	const struct apps_page *home = apps_resolve(d, 0);
	struct pm_page *page = home && !nav_busy() ? pm_acquire(d, home->path) : NULL;
	/* A launch would leave one of the language before to the strip, too */
	lv_obj_t *host = page && !pm_page_stale(page) ? pm_page_host(page) : NULL;

	pm_page_drop(page);
	return host;
}

lv_obj_t *nav_capture_host(nav_token_t token)
{
	lv_obj_t *nested;
	if (!nav_on_top(token))
		return NULL;
	nested = pm_settle();
	return nested ? nested : nav_host(token);
}

/* What the box was to have next is not wanted any more, nor a place in memory for it to run in */
static void keep_content(void)
{
	if (!s_launch.changing)
		return;
	gui_cancel(&s_launch);
	pm_swap_cancel(s_launch.page);
	if (s_launch.waits)
		am_cancel(s_launch.target);
	s_launch.changing = s_launch.changed = false;
}

static void release(void)
{
	struct launch r;

	keep_content();
	r = s_launch;
	if (r.covered)
		lv_obj_set_hidden(r.covered, false);
	if (r.borrowed) {
		if (r.hidden)
			lv_obj_set_hidden(pm_page_host(r.page), true);
		else
			pm_page_show(r.page);
	}
	if (!r.committed)
		am_cancel(r.target);
	pm_page_drop(r.page);
	s_launch = (struct launch){ 0 };
}

void nav_cancel(nav_token_t token)
{
	if (token && token == s_launch.token && !s_launch.committed)
		release();
}

int nav_commit(nav_token_t token)
{
	if (launch_commit(token, &launched))
		return -1;
	if (s_launch.covered)
		lv_obj_set_hidden(s_launch.covered, true);
	pm_page_show(s_launch.page);
	launched_alone();
	return 0;
}

int launch_commit(nav_token_t token, const struct layer *layer)
{
	const struct apps_desc *app = am_desc(s_launch.target);
	lv_obj_t *base;

	if (!nav_host(token) || s_launch.committed || pm_depth() || layer_push(layer))
		return -1;
	/* A phone may be long gone since the page was asked for: nav_follow() changes that then */
	if (s_launch.waits || need_waits(app, true) ? am_hold(s_launch.target) :
						      am_activate(s_launch.target)) {
		layer_remove(layer);
		return -1;
	}
	s_launch.layer = layer;
	base = root_host(root_index());
	if (base && base != nav_host(token) && !lv_obj_is_hidden(base))
		s_launch.covered = base;
	s_launch.committed = true;
	if (s_launch.waits)
		need_show(pm_page_host(s_launch.page), app);
	return 0;
}

int nav_leave(nav_token_t token)
{
	tr_finish(tr_for(nav_host(token)));
	if (!nav_host(token) || !s_launch.committed)
		return -1;
	if (am_activate(s_launch.previous))
		return -1;
	pm_unwind();
	layer_remove(s_launch.layer);
	release();
	return 0;
}

/* The launch ends as one whose app has ended: nav_poll() has its owner dismiss it */
static void give_up(void)
{
	LOG_WRN("nav: %s cannot %s", am_desc(s_launch.target)->name,
		s_launch.waits ? "go on with the phone" : "wait for the phone");
	keep_content();
	s_launch.failed = true;
}

/* A step of what the box is to have next, while the gui has nothing else to do. One that is to run
 * gets its place in memory with it, so that nothing is left to wait for */
static void build_content(void *unused)
{
	int rc = pm_swap_continue(s_launch.page);

	(void)unused;
	if (rc == 1 && s_launch.waits)
		rc = am_prepare(s_launch.target);
	else if (rc == 1)
		rc = need_fill(pm_swap_view(s_launch.page), am_desc(s_launch.target)) ? -1 : 1;
	if (rc == 1)
		s_launch.changed = true;
	else if (rc < 0 || gui_defer(build_content, &s_launch))
		give_up();
}

/*
 * What the box is to have next takes it, in one turn. The app starts before it is seen, as in
 * nav_commit(); it stops before the pages open over its own are closed, as in nav_leave()
 */
static void change_content(void)
{
	bool wait = !s_launch.waits;

	if (wait ? am_hold(s_launch.target) : am_activate(s_launch.target)) {
		give_up();
		return;
	}
	if (wait) {
		pm_unwind();
		need_show(pm_swap_view(s_launch.page), am_desc(s_launch.target));
	}
	if (pm_swap_take(s_launch.page)) {
		give_up();
		return;
	}
	s_launch.waits = wait;
	s_launch.changing = s_launch.changed = false;
	LOG_INF("nav: %s %s", am_desc(s_launch.target)->name,
		wait ? "waits for the phone" : "has the phone");
}

void nav_follow(void)
{
	const struct apps_desc *app = am_desc(s_launch.target);

	if (!s_launch.committed || s_launch.failed || app->needs == NULL)
		return;
	if (s_launch.waits)
		need_show(pm_page_host(s_launch.page), app);
	if (need_waits(app, !s_launch.waits) == s_launch.waits) {
		keep_content();
		/* The phone was gone as the launch was committed, and is back before the box
		 * changed */
		if (!s_launch.waits && am_state(s_launch.target) == AM_HELD &&
		    am_activate(s_launch.target))
			give_up();
		return;
	}
	if (!s_launch.changing) {
		s_launch.changing = true;
		if (s_launch.waits)
			tell(app);
		if (pm_swap_request(s_launch.page, s_launch.waits ? NULL : NEED_XML) ||
		    gui_defer(build_content, &s_launch))
			give_up();
	} else if (s_launch.changed && !gui_frame_busy() && !gui_pressed() &&
		   gui_text_settled(pm_swap_view(s_launch.page))) {
		change_content();
	}
}

/* Borrow only a resident face. Never move the strip for a preview. */
static size_t face_index(void)
{
	size_t i;
	for (i = 0; i < root_size(); i++)
		if (root_sys(i) == &face_page)
			break;
	return i;
}

bool nav_menu_entered(void)
{
	return s_menu;
}

bool nav_menu_has_face(void)
{
	return s_menu && face_index() < root_size();
}

lv_obj_t *nav_menu_face_host(void)
{
	size_t i = face_index();
	return s_menu && !nav_busy() && i < root_size() ? root_host(i) : NULL;
}

int nav_menu_home(void)
{
	lv_obj_t *covered = root_host(root_index());
	size_t i = face_index();

	if (!s_menu || nav_busy() || i == root_size() || root_focus(i))
		return -1;
	gui_still_cover(covered, false);
	gui_still_cover(root_host(i), true);
	s_before_menu = NULL;
	return 0;
}

bool nav_poll(void)
{
	const struct layer *top = layer_top();
	am_collect();
	if (!top || (am_foreground() && !s_launch.failed))
		return false;
	if (s_launch.committed)
		return top == s_launch.layer || !strcmp(top->name, "app");
	if (!s_menu && !nav_busy() && root_current() && !tr_for(root_host(root_index())) &&
	    (!strcmp(top->name, "root") || !strcmp(top->name, "app"))) {
		const struct am_app *a = am_find(root_current());
		if (am_state(a) != AM_RECLAIMING && am_state(a) != AM_FAILED)
			return false;
		pm_unwind();
		for (size_t i = 0; i < root_size(); i++) {
			if (root_sys(i) == &face_page) {
				lv_obj_t *old = root_host(root_index());
				lv_obj_set_hidden(old, true);
				if (root_focus(i))
					lv_obj_set_hidden(old, false);
				else
					lv_obj_set_hidden(root_host(i), false);
				break;
			}
		}
	}
	return false;
}
