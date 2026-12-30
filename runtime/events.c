// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Apps' events: the subscription to an app's event topic, and its inbox in the kernel.
 *
 * The subscription runs on an executor of the app's own, which only its thread runs, in its
 * wait call; so the subscription's callback, which puts each event in the inbox, runs there as
 * well. Publishers only queue the event and kick the executor, which posts the semaphore the
 * app's thread waits on. Suspending and ending the app post it too, so that the call returns
 * and the thread stops as it leaves it.
 */
#include "internal.h"

#include "runtime/isolation/user.h"

#include <string.h>

const struct dc_field rtm_event_fields[3] = {
	DC_FIELD(struct rtm_event, callback, DC_STR),
	DC_FIELD(struct rtm_event, user_data, DC_STR),
	DC_FIELD(struct rtm_event, code, DC_U32),
};

/* Any thread, one that published to the app: the semaphore lasts as long as the executor */
static void kick(void *user)
{
	osal_sem_post(user);
}

/* On the app's thread: the oldest event goes if the inbox is full */
static void on_event(const struct dc_topic *t, const void *data, void *user)
{
	struct rtm_app *app = user;
	uint32_t len = CONFIG_JANUS_APP_EVENT_QUEUE_LEN;

	(void)t;
	if (app->count == len) {
		app->head = (app->head + 1) % len;
		app->count--;
		app->dropped++;
	}
	memcpy(&app->inbox[(app->head + app->count) % len], data, sizeof(struct rtm_event));
	app->count++;
}

int rtm_events_open(struct rtm_app *app)
{
	if (app->events == NULL)
		return RTM_OK;
	app->inbox = osal_malloc(CONFIG_JANUS_APP_EVENT_QUEUE_LEN * sizeof(struct rtm_event));
	app->wake = osal_sem_create(0, 1);
	if (app->inbox == NULL || app->wake == NULL)
		goto err;
	app->exec = dc_exec_create(kick, app->wake);
	if (app->exec == NULL)
		goto err;
	app->sub = dc_subscribe(app->events, app->exec, on_event, app);
	if (app->sub == NULL)
		goto err;
	return RTM_OK;

err:
	rtm_events_close(app);
	return RTM_ENOMEM;
}

void rtm_events_close(struct rtm_app *app)
{
	osal_irq_state_t key;
	osal_sem_t wake;

	if (app->sub != NULL)
		app->dropped += dc_sub_dropped(app->sub);
	dc_unsubscribe(app->sub);
	app->sub = NULL;
	/*
	 * Nothing uses the executor now, and nothing runs it: the app's thread is gone. It is only
	 * busy while a publish on another thread is still kicking it, which a moment ends.
	 */
	while (app->exec != NULL && dc_exec_delete(app->exec) == DC_EBUSY)
		osal_sleep_ms(1);
	app->exec = NULL;
	/* Never kicked again; taken under the lock, as an end or a suspend posts it under it */
	key = osal_irq_lock();
	wake = app->wake;
	app->wake = NULL;
	osal_irq_unlock(key);
	osal_sem_delete(wake);
	osal_free(app->inbox);
	app->inbox = NULL;
}

void rtm_events_wake_locked(struct rtm_app *app)
{
	if (app->wake != NULL)
		osal_sem_post(app->wake);
}

static bool running(struct rtm_app *app)
{
	osal_irq_state_t key = osal_irq_lock();
	bool run = app->state == RTM_APP_RUNNING;

	osal_irq_unlock(key);
	return run;
}

int rtm_events_wait(struct rtm_app *app, void *buf, size_t size, uint32_t timeout_ms)
{
	uint32_t len = CONFIG_JANUS_APP_EVENT_QUEUE_LEN;
	uint32_t t0 = osal_time_ms(), waited;

	if (app->events == NULL || size < sizeof(struct rtm_event))
		return RTM_EINVAL;
	for (;;) {
		dc_exec_run(app->exec);
		if (app->count > 0) {
			/* Taken only once it is the app's: a bad buf leaves it for the next call */
			if (rtm_user_copy_to(buf, &app->inbox[app->head],
					     sizeof(struct rtm_event)) != RTM_OK)
				return RTM_EFAULT;
			app->head = (app->head + 1) % len;
			app->count--;
			return sizeof(struct rtm_event);
		}
		if (!running(app))
			return RTM_ETIMEOUT;
		waited = osal_time_ms() - t0;
		if (timeout_ms != RTM_FOREVER && waited >= timeout_ms)
			return RTM_ETIMEOUT;
		/*
		 * Woken for an event, a suspend or an end, or for nothing: a post left from before
		 */
		osal_sem_wait(app->wake,
			      timeout_ms == RTM_FOREVER ? OSAL_WAIT_FOREVER : timeout_ms - waited);
	}
}

uint32_t rtm_app_events_dropped(rtm_app_t app)
{
	return app->dropped + (app->sub != NULL ? dc_sub_dropped(app->sub) : 0);
}
