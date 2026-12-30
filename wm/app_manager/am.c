// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The app manager: a row per app, with the runtime's handle of its thread, which never leaves
 * here. A system surface's row has no handle: its controller enters when it becomes the
 * foreground and leaves when the foreground moves away (docs/architecture/system-surfaces.md).
 * The foreground can be held: it is in front, and nothing of it runs (am_hold()).
 */
#include "wm/app_manager.h"

#include "osal/osal.h"
#include "runtime/app.h"

#include <string.h>

struct am_app {
	const struct apps_desc *desc;
	enum am_state state;
	uint64_t used;
	rtm_app_t app;
};

static struct am_app *s_apps;
static size_t s_n;
static struct am_app *s_fg;
/* s_fg is held. Its state is what is left of it meanwhile: registered, starting or suspended */
static bool s_held;
static struct am_stats totals;
static uint64_t recency;
static bool pressure_eviction;

bool am_take_pressure_eviction(void)
{
	bool evicted = pressure_eviction;
	pressure_eviction = false;
	return evicted;
}

/* The controller of a's system surface; NULL for an application */
static const struct apps_system *surface(const struct am_app *a)
{
	return a->desc->system;
}

/* The row a points at, to change it; NULL unless it is one of the table's */
static struct am_app *row(const struct am_app *a)
{
	for (size_t i = 0; i < s_n; i++)
		if (a == &s_apps[i])
			return &s_apps[i];
	return NULL;
}

int am_init(const struct apps_desc *const *apps, size_t n)
{
	if (apps == NULL || n >= SIZE_MAX / sizeof(*s_apps) || s_apps != NULL)
		return -1;
	/* Never none: a table there is says that this has been called */
	s_apps = osal_malloc((n + 1) * sizeof(*s_apps));
	if (s_apps == NULL)
		return -1;
	for (size_t i = 0; i < n; i++)
		s_apps[i] = (struct am_app){ .desc = apps[i] };
	if (apps_register(apps, n)) {
		osal_free(s_apps);
		s_apps = NULL;
		return -1;
	}
	s_n = n;
	return 0;
}

const struct am_app *am_find(const char *name)
{
	for (size_t i = 0; name != NULL && i < s_n; i++) {
		if (strcmp(s_apps[i].desc->name, name) == 0)
			return &s_apps[i];
	}
	return NULL;
}

const struct apps_desc *am_desc(const struct am_app *a)
{
	return a != NULL ? a->desc : NULL;
}

enum am_state am_state(const struct am_app *a)
{
	if (!a)
		return AM_REGISTERED;
	if (a->app && a->state != AM_STARTING && !rtm_app_alive(a->app))
		return AM_RECLAIMING;
	return s_held && a == s_fg ? AM_HELD : a->state;
}

const struct am_app *am_collect(void)
{
	const struct am_app *lost = NULL;
	for (size_t i = 0; i < s_n; i++) {
		struct am_app *a = &s_apps[i];
		if (!a->app || a->state == AM_STARTING || rtm_app_alive(a->app))
			continue;
		/* One that is held can wait for its last instance to go */
		if (s_fg == a && !s_held) {
			s_fg = NULL;
			lost = a;
		}
		if (rtm_app_wait(a->app, OSAL_NO_WAIT) != RTM_OK)
			continue;
		if (rtm_app_delete(a->app) != RTM_OK)
			continue;
		a->app = NULL;
		if (a->state == AM_RECLAIMING) {
			a->state = AM_REGISTERED;
			totals.reclaimed++;
		} else {
			a->state = AM_FAILED;
			totals.unexpected++;
		}
	}
	return lost;
}

static struct am_app *oldest(enum am_state state, size_t keep)
{
	size_t count = 0;
	struct am_app *victim = NULL;
	for (size_t i = 0; i < s_n; i++) {
		struct am_app *a = &s_apps[i];
		if (a == s_fg || a->state != state ||
		    (state == AM_SUSPENDED && !(a->desc->flags & APP_RESTARTABLE)))
			continue;
		count++;
		if (!victim || victim->used > a->used)
			victim = a;
	}
	return count > keep ? victim : NULL;
}

static bool reclaim(size_t keep)
{
	struct am_app *a = oldest(AM_SUSPENDED, keep);
	if (!a || rtm_app_kill(a->app) != RTM_OK)
		return false;
	a->state = AM_RECLAIMING;
	return true;
}

void am_trim(size_t keep)
{
	am_collect();
	while (reclaim(keep)) {
	}
}

static void balance(void)
{
	struct osal_heap_stats h;
	struct am_app *a;
	bool pressure =
		(!osal_heap_stats(&h) && h.size - h.used < 2u * CONFIG_JANUS_APP_STACK_SIZE);
#ifdef CONFIG_USERSPACE
	pressure |=
		(!osal_kernel_heap_stats(&h) && h.size - h.used < 2u * CONFIG_JANUS_APP_STACK_SIZE);
#endif
	while ((a = oldest(AM_BACKGROUND, CONFIG_JANUS_BACKGROUND_APPS))) {
		if (rtm_app_suspend(a->app) != RTM_OK)
			break;
		a->state = AM_SUSPENDED;
	}
	if (pressure) {
		am_collect();
		while (reclaim(0))
			pressure_eviction = true;
	} else {
		am_trim(CONFIG_JANUS_SUSPENDED_APPS);
	}
}

void am_hint(const struct am_app *app)
{
	struct am_app *a = row(app);
	/* A system surface is ready at once: nothing to reserve */
	if (a && !surface(a) && a->state == AM_REGISTERED && !(a->desc->flags & APP_UNAVAILABLE))
		a->state = AM_PREPARING;
}

void am_cancel(const struct am_app *app)
{
	struct am_app *a = row(app);
	if (!a)
		return;
	if (a->state == AM_STARTING) {
		if (rtm_app_delete(a->app) != RTM_OK)
			return;
		a->app = NULL;
	} else if (a->state != AM_PREPARING)
		return;
	a->state = AM_REGISTERED;
}

int am_prepare(const struct am_app *app)
{
	struct am_app *a = row(app);
	const struct apps_desc *d;
	struct rtm_block block;
	struct rtm_app_config cfg;
	if (!a || (a->desc->flags & APP_UNAVAILABLE))
		return -1;
	if (surface(a))
		return 1;
	am_collect();
	if (a->app)
		return am_state(a) == AM_RECLAIMING ? 0 : 1;
	d = a->desc;
	if (a->state == AM_FAILED && !(d->flags & APP_RESTARTABLE))
		return -1;
	cfg = (struct rtm_app_config){
		.name = d->name,
		.blocks = &block,
		.nblocks = rtm_app_memory(d->name, &block) ? 1 : 0,
		.entry = d->entry,
		.topics = d->topics,
		.ntopics = d->ntopics,
		.events = d->events,
	};
	a->app = rtm_app_create(&cfg);
	if (!a->app) {
		a->state = AM_PREPARING;
		for (size_t i = 0; i < s_n; i++)
			if (s_apps[i].state == AM_RECLAIMING)
				return 0;
		if (reclaim(0)) {
			pressure_eviction = true;
			return 0;
		}
		totals.failures++;
		a->state = AM_REGISTERED;
		return -1;
	}
	a->state = AM_STARTING;
	return 1;
}

/* A successful runtime resume can also mean the old instance was
 * already ending. Never publish it before checking the live threads. */
static int start(struct am_app *a, bool suspended)
{
	if (am_prepare(a) != 1) {
		am_cancel(a);
		return -1;
	}
	if (a->state != AM_STARTING)
		return 0;
	if (rtm_app_start(a->app) != RTM_OK) {
		am_cancel(a);
		totals.failures++;
		pressure_eviction |= reclaim(0);
		return -1;
	}
	totals.starts++;
	a->state = AM_BACKGROUND;
	if (!rtm_app_alive(a->app))
		return -1;
	if (suspended) {
		if (rtm_app_suspend(a->app) != RTM_OK) {
			rtm_app_kill(a->app);
			a->state = AM_RECLAIMING;
			return -1;
		}
		a->state = AM_SUSPENDED;
		a->used = ++recency;
	}
	return 0;
}

int am_start(const struct am_app *app)
{
	struct am_app *a = row(app);
	if (a && surface(a))
		return 0;
	/* One that is held waits for am_activate() */
	if (!a || am_state(a) == AM_HELD || start(a, true))
		return -1;
	balance();
	return am_state(a) == AM_RECLAIMING ? -1 : 0;
}

int am_activate(const struct am_app *app)
{
	struct am_app *a = row(app);
	if (app && (!a || (surface(a) ? am_prepare(a) != 1 : start(a, false))))
		return -1;
	return am_set_foreground(app);
}

/* a, an application's row, runs: its thread resumed and alive */
static bool resume(struct am_app *a)
{
	return rtm_app_resume(a->app) == RTM_OK && rtm_app_state(a->app) == RTM_APP_RUNNING &&
	       rtm_app_alive(a->app);
}

/* a, which runs, stops: a surface leaves, an application is suspended, unless it may go on behind
 * the foreground */
static void stop(struct am_app *a, bool behind)
{
	if (surface(a)) {
		a->state = AM_REGISTERED;
		surface(a)->leave();
	} else if (behind && (a->desc->flags & APP_BACKGROUND)) {
		a->state = AM_BACKGROUND;
	} else {
		rtm_app_suspend(a->app);
		a->state = AM_SUSPENDED;
	}
}

/* The foreground moves away. One that was held does not run: only its place is given back */
static void retire(struct am_app *old)
{
	if (s_held)
		am_cancel(old);
	else
		stop(old, true);
}

int am_set_foreground(const struct am_app *app)
{
	struct am_app *a = row(app);
	struct am_app *old = s_fg;
	if (app && (!a || (!surface(a) && !rtm_app_alive(a->app))))
		return -1;
	if (a == old && !s_held)
		return 0;
	/* A surface that refuses to enter stays where it is, and so does the foreground */
	if (a && (surface(a) ? surface(a)->enter() != 0 : !resume(a)))
		return -1;
	if (old && old != a)
		retire(old);
	s_fg = a;
	s_held = false;
	if (a) {
		a->state = AM_FOREGROUND;
		a->used = ++recency;
	}
	balance();
	return 0;
}

int am_hold(const struct am_app *app)
{
	struct am_app *a = row(app);

	/* What am_prepare() would refuse for good is not worth waiting for */
	if (!a || (a->desc->flags & APP_UNAVAILABLE) ||
	    (a->state == AM_FAILED && !(a->desc->flags & APP_RESTARTABLE)))
		return -1;
	if (a == s_fg && s_held)
		return 0;
	if (s_fg && s_fg != a)
		retire(s_fg);
	if (a == s_fg || a->state == AM_BACKGROUND)
		stop(a, false);
	s_fg = a;
	s_held = true;
	a->used = ++recency;
	balance();
	return 0;
}

const struct am_app *am_foreground(void)
{
	return s_fg && (s_held || surface(s_fg) || rtm_app_alive(s_fg->app)) ? s_fg : NULL;
}

void am_stats(struct am_stats *out)
{
	*out = totals;
	out->registered = s_n;
	for (size_t i = 0; i < s_n; i++) {
		enum am_state state = am_state(&s_apps[i]);
		out->resident += s_apps[i].app != NULL;
		out->background += state == AM_BACKGROUND;
		out->suspended += state == AM_SUSPENDED;
		out->reclaiming += state == AM_RECLAIMING;
		out->system += surface(&s_apps[i]) != NULL;
	}
}
