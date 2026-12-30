// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Apps: their life from creation to deletion, and the policy for their faults. Written on
 * runtime/isolation and osal only.
 */
#include "internal.h"

#include "runtime/isolation/fault.h"

#include <string.h>

/* Every app, under the lock */
static struct rtm_app *s_apps;
/* Set once by the first rtm_init() that succeeds, before any app is made */
static bool s_ready;

/* Under the lock: the app whose domain d is */
static struct rtm_app *app_of_domain(rtm_domain_t d)
{
	struct rtm_app *app;

	if (d == NULL)
		return NULL;
	for (app = s_apps; app != NULL; app = app->next) {
		if (app->domain == d)
			return app;
	}
	return NULL;
}

/*
 * The app the calling thread belongs to, from its system call handlers, or NULL. It cannot be
 * deleted while its thread runs.
 */
struct rtm_app *rtm_app_current(void)
{
	rtm_thread_t self = rtm_thread_self();
	osal_irq_state_t key;
	struct rtm_app *app;

	if (self == NULL)
		return NULL;
	key = osal_irq_lock();
	app = app_of_domain(rtm_thread_domain(self));
	osal_irq_unlock(key);
	return app;
}

/* Kernel threads may manage apps; interrupts and apps' system call handlers may not */
static bool may_manage(void)
{
	return !osal_in_isr() && rtm_thread_self() == NULL;
}

/*
 * Every thread of the app is killed, but spare, which is ending already, and one still being
 * created, which rtm_app_start() kills once it is. Only the first way to end counts: once the
 * app is ending, the reason stays.
 */
void rtm_app_end_locked(struct rtm_app *app, enum rtm_end_reason reason, int code,
			rtm_thread_t spare)
{
	if (app->state != RTM_APP_RUNNING && app->state != RTM_APP_SUSPENDED)
		return;
	app->state = RTM_APP_ENDING;
	app->reason = reason;
	app->code = code;
	for (int i = 0; i < RTM_APP_THREADS; i++) {
		rtm_thread_t t = app->threads[i];

		if (t != NULL && t != SLOT_RESERVED && t != spare)
			rtm_thread_kill(t);
	}
	/* One waiting for an event would otherwise only end once one came */
	rtm_events_wake_locked(app);
}

/* Its last thread is gone: free its domain and its events, and tell the waiters */
static void app_finish(struct rtm_app *app)
{
	osal_irq_state_t key;

	rtm_events_close(app);
	rtm_domain_delete(app->domain);
	key = osal_irq_lock();
	app->domain = NULL;
	/* An observer may delete the handle as soon as ENDED is visible.
     * Publish the event in the same critical section, last use of app. */
	app->state = RTM_APP_ENDED;
	osal_event_set(app->ended, 1);
	osal_irq_unlock(key);
}

/* isolation's end handler, on runtime's reaper: a thread of an app is about to be reclaimed */
static void on_thread_end(rtm_thread_t t)
{
	struct rtm_app *app;
	osal_irq_state_t key;
	bool last = false;

	key = osal_irq_lock();
	app = app_of_domain(rtm_thread_domain(t));
	if (app != NULL) {
		/* Not found while rtm_app_start() is still making it: it then leaves the slot */
		for (int i = 0; i < RTM_APP_THREADS; i++) {
			if (app->threads[i] == t)
				app->threads[i] = NULL;
		}
		last = --app->nthreads == 0;
		/* Nobody ended it first: its thread returned */
		if (last && (app->state == RTM_APP_RUNNING || app->state == RTM_APP_SUSPENDED)) {
			app->state = RTM_APP_ENDING;
			app->reason = RTM_END_RETURNED;
		}
	}
	osal_irq_unlock(key);
	if (last)
		app_finish(app);
}

/*
 * isolation's fault handler, in the fault's context with interrupts off: an app whose thread
 * faults ends whole. isolation ends the faulting thread itself.
 */
static void on_fault(const struct rtm_fault *f)
{
	struct rtm_app *app;
	osal_irq_state_t key;

	if (!f->contained)
		return;
	key = osal_irq_lock();
	app = app_of_domain(f->domain);
	if (app != NULL)
		rtm_app_end_locked(app, RTM_END_FAULT, 0, f->thread);
	osal_irq_unlock(key);
}

int rtm_init(void)
{
	int ret = rtm_thread_init();

	if (ret != RTM_OK)
		return ret;
	rtm_syscall_set_handler(rtm_calls_dispatch);
	rtm_fault_set_handler(on_fault);
	rtm_thread_set_end_handler(on_thread_end);
	s_ready = true;
	return RTM_OK;
}

/*
 * Named "<app>/<short name>", the short name not empty, without a '/', and short enough for the
 * app to give it
 */
static bool named_after(const struct dc_topic *t, const char *app)
{
	size_t len = strlen(app);
	const char *short_name;

	if (!t->name || strncmp(t->name, app, len) != 0 || t->name[len] != '/')
		return false;
	short_name = t->name + len + 1;

	return short_name[0] != '\0' && strchr(short_name, '/') == NULL &&
	       strlen(short_name) < CONFIG_JANUS_APP_TOPIC_NAME_MAX;
}

bool rtm_app_topics_valid(const char *name, const struct dc_topic *const *topics, size_t count,
			  const struct dc_topic *ev)
{
	if (!name || !*name || (count > 0 && topics == NULL))
		return false;
	for (size_t i = 0; i < count; i++) {
		const struct dc_topic *t = topics[i];

		if (t == NULL || t->kind != DC_STATE || !named_after(t, name) ||
		    t->size > CONFIG_JANUS_APP_PUBLISH_MAX)
			return false;
		for (size_t k = 0; k < i; k++)
			if (!strcmp(t->name, topics[k]->name))
				return false;
		if (ev && ev->name && !strcmp(t->name, ev->name))
			return false;
	}
	return ev == NULL || (ev->kind == DC_EVENT && ev->size == sizeof(struct rtm_event) &&
			      named_after(ev, name));
}

rtm_app_t rtm_app_create(const struct rtm_app_config *cfg)
{
	struct rtm_app *app;
	osal_irq_state_t key;

	if (cfg == NULL || cfg->name == NULL || cfg->entry == NULL || cfg->nblocks < 0 ||
	    cfg->nblocks > rtm_domain_max_blocks() || (cfg->nblocks > 0 && cfg->blocks == NULL) ||
	    !may_manage() || !s_ready)
		return NULL;
	app = osal_malloc(sizeof(*app));
	if (app == NULL)
		return NULL;
	memset(app, 0, sizeof(*app));
	strncpy(app->name, cfg->name, sizeof(app->name) - 1);
	app->entry = cfg->entry;
	app->arg = cfg->arg;
	app->state = RTM_APP_CREATED;
	if (!rtm_app_topics_valid(app->name, cfg->topics, cfg->ntopics, cfg->events)) {
		osal_free(app);
		return NULL;
	}
	app->topics = cfg->topics;
	app->ntopics = cfg->ntopics;
	app->events = cfg->events;
	if (app->ntopics > 0) {
		app->publish = osal_malloc(CONFIG_JANUS_APP_PUBLISH_MAX);
		if (app->publish == NULL)
			goto err;
	}
	app->domain = rtm_domain_create();
	app->ended = osal_event_create();
	if (app->domain == NULL || app->ended == NULL || rtm_events_open(app) != RTM_OK)
		goto err;
	for (int i = 0; i < cfg->nblocks; i++) {
		const struct rtm_block *b = &cfg->blocks[i];

		if (rtm_domain_add(app->domain, b->start, b->size, b->flags) != RTM_OK)
			goto err;
	}

	key = osal_irq_lock();
	app->next = s_apps;
	s_apps = app;
	osal_irq_unlock(key);
	return app;

err:
	rtm_events_close(app);
	osal_free(app->publish);
	if (app->domain != NULL)
		rtm_domain_delete(app->domain);
	if (app->ended != NULL)
		osal_event_delete(app->ended);
	osal_free(app);
	return NULL;
}

/*
 * The thread's slot is taken before the thread is made, so that a kill meanwhile counts it,
 * and filled after. A thread of higher priority than the caller runs, and may even end and be
 * reclaimed, before rtm_thread_create() returns; it then leaves the slot empty.
 */
int rtm_app_start(rtm_app_t app)
{
	osal_irq_state_t key;
	rtm_thread_t t;

	if (app == NULL || !may_manage())
		return RTM_EINVAL;
	key = osal_irq_lock();
	if (app->state != RTM_APP_CREATED) {
		osal_irq_unlock(key);
		return RTM_EINVAL;
	}
	app->state = RTM_APP_RUNNING;
	app->threads[0] = SLOT_RESERVED;
	app->nthreads = 1;
	osal_irq_unlock(key);

	t = rtm_thread_create(app->domain, app->name, app->entry, app->arg,
			      CONFIG_JANUS_APP_STACK_SIZE, CONFIG_JANUS_APP_PRIO);

	key = osal_irq_lock();
	if (t == NULL) {
		/* An interrupt may have killed it meanwhile; it was never started after all */
		app->threads[0] = NULL;
		app->nthreads = 0;
		app->state = RTM_APP_CREATED;
		app->reason = RTM_END_NONE;
		app->code = 0;
		osal_irq_unlock(key);
		return RTM_ENOMEM;
	}
	app->threads[0] = app->nthreads > 0 ? t : NULL;
	/* Killed, or suspended, while it was being made */
	if (app->nthreads > 0 && app->state == RTM_APP_SUSPENDED)
		rtm_thread_suspend(t);
	else if (app->nthreads > 0 && app->state != RTM_APP_RUNNING)
		rtm_thread_kill(t);
	osal_irq_unlock(key);
	return RTM_OK;
}

int rtm_app_kill(rtm_app_t app)
{
	osal_irq_state_t key;
	bool alive = false;
	int ret = RTM_OK;

	if (app == NULL || rtm_thread_self() != NULL)
		return RTM_EINVAL;
	key = osal_irq_lock();
	for (int i = 0; i < RTM_APP_THREADS; i++) {
		rtm_thread_t t = app->threads[i];

		if (t == SLOT_RESERVED || (t != NULL && rtm_thread_alive(t)))
			alive = true;
	}
	if (app->state == RTM_APP_CREATED)
		ret = RTM_EINVAL;
	/*
	 * A thread that has returned is not killed: the app ended first by returning, which
	 * on_thread_end() records once the thread is reclaimed
	 */
	else if (alive)
		rtm_app_end_locked(app, RTM_END_KILLED, 0, NULL);
	osal_irq_unlock(key);
	return ret;
}

/*
 * Between running and suspended, from and to as given; the other states stay. Each thread
 * of the app gets op, but one still being created, which rtm_app_start() suspends once it is.
 */
static int app_switch(rtm_app_t app, enum rtm_app_state from, enum rtm_app_state to,
		      int (*op)(rtm_thread_t t))
{
	osal_irq_state_t key;
	int ret = RTM_OK;

	if (app == NULL || !may_manage())
		return RTM_EINVAL;
	key = osal_irq_lock();
	if (app->state == RTM_APP_CREATED) {
		ret = RTM_EINVAL;
	} else if (app->state == from) {
		app->state = to;
		for (int i = 0; i < RTM_APP_THREADS; i++) {
			rtm_thread_t t = app->threads[i];

			if (t != NULL && t != SLOT_RESERVED)
				op(t);
		}
		/* A suspend stops a thread waiting for an event as it leaves the call */
		if (to == RTM_APP_SUSPENDED)
			rtm_events_wake_locked(app);
	}
	osal_irq_unlock(key);
	return ret;
}

int rtm_app_suspend(rtm_app_t app)
{
	return app_switch(app, RTM_APP_RUNNING, RTM_APP_SUSPENDED, rtm_thread_suspend);
}

int rtm_app_resume(rtm_app_t app)
{
	return app_switch(app, RTM_APP_SUSPENDED, RTM_APP_RUNNING, rtm_thread_resume);
}

int rtm_app_wait(rtm_app_t app, uint32_t timeout_ms)
{
	if (app == NULL || !may_manage())
		return RTM_EINVAL;
	return osal_event_wait(app->ended, 1, 0, timeout_ms, NULL);
}

bool rtm_app_alive(rtm_app_t app)
{
	osal_irq_state_t key;
	bool alive = false;
	if (!app)
		return false;
	key = osal_irq_lock();
	if (app->state == RTM_APP_RUNNING || app->state == RTM_APP_SUSPENDED) {
		for (int i = 0; i < RTM_APP_THREADS; i++) {
			rtm_thread_t t = app->threads[i];
			if (t && t != SLOT_RESERVED && rtm_thread_alive(t)) {
				alive = true;
				break;
			}
		}
	}
	osal_irq_unlock(key);
	return alive;
}

enum rtm_app_state rtm_app_state(rtm_app_t app)
{
	return app->state;
}

enum rtm_end_reason rtm_app_end_reason(rtm_app_t app)
{
	return app->reason;
}

int rtm_app_exit_code(rtm_app_t app)
{
	return app->code;
}

int rtm_app_delete(rtm_app_t app)
{
	struct rtm_app **pp;
	osal_irq_state_t key;
	bool created;

	if (app == NULL || !may_manage())
		return RTM_EINVAL;
	key = osal_irq_lock();
	created = app->state == RTM_APP_CREATED;
	if (!created && app->state != RTM_APP_ENDED) {
		osal_irq_unlock(key);
		return RTM_EINVAL;
	}
	for (pp = &s_apps; *pp != NULL; pp = &(*pp)->next) {
		if (*pp == app) {
			*pp = app->next;
			break;
		}
	}
	osal_irq_unlock(key);

	if (created) {
		rtm_events_close(app);
		rtm_domain_delete(app->domain);
	}
	osal_event_delete(app->ended);
	osal_free(app->publish);
	osal_free(app);
	return RTM_OK;
}
