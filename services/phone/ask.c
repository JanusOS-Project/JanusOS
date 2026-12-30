// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The question whether somebody may connect, see ask.h. The link says on its own threads and
 * Bluetooth's that one begins and is over: it is left in s_news, and becomes phone/pairing on the
 * system work queue, as phone/pair_reply becomes the link's call there. So the rest of the state
 * needs no lock.
 */
#include "phone/ask.h"

#include "core/svc.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/phone.h"
#include "link/client.h"
#include "link/pairing.h"
#include "osal/log.h"
#include "osal/osal.h"

#include <string.h>

LOG_MODULE_DECLARE(svc, CONFIG_JANUS_SVC_LOG_LEVEL);

/* How long phone/pairing says how it went, as phone.h has it. The link asks nothing meanwhile */
#define SHOW_MS LINK_PAIRING_REST_MS

/* What the link has said and news_work() has not seen. A later question replaces it all */
struct news {
	const struct ask_from *from;
	uint32_t number, until_ms;
	bool over;
	bool yes;
};

/* Guards s_news */
static osal_mutex_t s_lock;
static struct news s_news;
static osal_work_t s_news_w, s_idle_w;

/* The system work queue's own: phone/pairing as published, and who is asking */
static struct dc_phone_pairing s_pairing;
static const struct ask_from *s_from;

static void show(enum dc_pairing_state state)
{
	s_pairing.state = (uint8_t)state;
	if (state != DC_PAIRING_ASKING)
		s_pairing.until_ms = 0;
	if (state == DC_PAIRING_IDLE)
		s_pairing.number = 0;
	dc_publish(&dc_phone_pairing, &s_pairing, sizeof(s_pairing));
}

static void idle_work(void *arg)
{
	(void)arg;
	if (s_pairing.state == DC_PAIRING_DONE || s_pairing.state == DC_PAIRING_FAILED)
		show(DC_PAIRING_IDLE);
}

static void news_work(void *arg)
{
	struct news n;

	(void)arg;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	n = s_news;
	memset(&s_news, 0, sizeof(s_news));
	osal_mutex_unlock(s_lock);
	if (n.from != NULL) {
		s_from = n.from;
		s_pairing.number = n.number;
		s_pairing.until_ms = n.until_ms;
		show(DC_PAIRING_ASKING);
	}
	if (n.over) {
		show(n.yes ? DC_PAIRING_DONE : DC_PAIRING_FAILED);
		osal_work_schedule(s_idle_w, SHOW_MS);
	}
}

void ask_begin(const struct ask_from *from, uint32_t number)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_news.from = from;
	s_news.number = number;
	s_news.until_ms = osal_time_ms() + from->ms;
	s_news.over = false;
	osal_mutex_unlock(s_lock);
	osal_work_submit(s_news_w);
}

void ask_over(bool yes)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_news.over = true;
	s_news.yes = yes;
	osal_mutex_unlock(s_lock);
	osal_work_submit(s_news_w);
}

/* ---- a client of the serial service, on the link's thread */

static const struct ask_from s_client = { .reply = link_client_reply, .ms = LINK_CLIENT_MS };

static void on_ask(uint32_t number, uint8_t who, void *user)
{
	/* A page and an app are asked about in the same words */
	(void)who;
	(void)user;
	ask_begin(&s_client, number);
}

static void on_over(bool allowed, void *user)
{
	(void)user;
	ask_over(allowed);
}

static const struct link_client_ops s_ops = { .ask = on_ask, .over = on_over };

/* ---- the command, on the system work queue */

static void on_pair_reply(dc_call_t call, const void *args, void *user)
{
	const struct dc_phone_pair_reply *a = args;

	(void)user;
	/* The link looks at the number as well: its question may be over, the news on its way */
	if (s_pairing.state != DC_PAIRING_ASKING ||
	    !s_from->reply(s_pairing.number, a->accept != 0)) {
		dc_reply(call, DC_ENODATA, NULL);
		return;
	}
	/* Of a phone, whose user has a yes to give too. A page is let in at once */
	if (a->accept)
		show(DC_PAIRING_WAITING);
	dc_reply(call, DC_OK, NULL);
}

int ask_start(void)
{
	s_lock = osal_mutex_create();
	s_news_w = osal_work_create(svc_system_q(), news_work, NULL);
	s_idle_w = osal_work_create(svc_system_q(), idle_work, NULL);
	if (s_lock == NULL || s_news_w == NULL || s_idle_w == NULL ||
	    dc_command_handle(&dc_phone_pair_reply, svc_system_ex(), on_pair_reply, NULL) !=
		    DC_OK) {
		LOG_ERR("cannot ask who may connect");
		return -1;
	}
	show(DC_PAIRING_IDLE);
	link_client_set(&s_ops, NULL);
	return 0;
}
