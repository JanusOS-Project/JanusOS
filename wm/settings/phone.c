// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The Phone page of Settings and the page to forget the phone. The pages show phone/link by
 * themselves. Here a tap becomes a command, one of each at a time, and its reply a notice.
 */

#include "phone.h"

#include "../overlay/notice.h"
#include "datacenter/topics/phone.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "wm/page_manager.h"

#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* How long the phone may take to answer: it is asked over the air */
#define RING_REPLY_MS 5000
/* The bonds are deleted from the flash */
#define FORGET_REPLY_MS 3000
/* How long the phone rings */
#define RING_S 10

static dc_call_t ringing, forgetting;

bool phone_known(void)
{
	struct dc_phone_link link = { .state = DC_PHONE_UNAVAILABLE };

	dc_read(&dc_phone_link, &link, sizeof(link));
	return link.state == DC_PHONE_AWAY || link.state == DC_PHONE_CONNECTED;
}

static void drop(dc_call_t *call)
{
	if (*call)
		dc_call_cancel(*call);
	*call = NULL;
}

static void on_ring(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	ringing = NULL;
	if (status != DC_OK)
		LOG_WRN("settings: the phone does not ring: %d", status);
	notice_show(status == DC_OK ? "@phone.ringing" : "@phone.ring_failed");
}

static void on_forget(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	forgetting = NULL;
	if (status != DC_OK) {
		LOG_WRN("settings: the phone is not forgotten: %d", status);
		notice_show("@phone.forget_failed");
		return;
	}
	notice_show("@phone.forgotten");
	(void)pm_back();
}

static void ring(void)
{
	const struct dc_phone_find find = { .seconds = RING_S };
	int rc;

	if (ringing)
		return;
	rc = dc_call(&dc_phone_find, &find, sizeof(find), gui_dc_exec(), on_ring, NULL,
		     RING_REPLY_MS, &ringing);
	if (rc != DC_OK)
		on_ring(rc, NULL, NULL);
}

static void forget(void)
{
	int rc;

	if (forgetting)
		return;
	rc = dc_call(&dc_phone_forget, NULL, 0, gui_dc_exec(), on_forget, NULL, FORGET_REPLY_MS,
		     &forgetting);
	if (rc != DC_OK)
		on_forget(rc, NULL, NULL);
}

void phone_event(const char *callback)
{
	/* A tap's event can come here after its page has gone */
	if (pm_depth() == 0)
		return;
	if (!strcmp(callback, "ringPhone"))
		ring();
	else if (!strcmp(callback, "forgetPhone"))
		forget();
}

void phone_closed(const char *page)
{
	if (!strcmp(page, "phone"))
		drop(&ringing);
	else if (!strcmp(page, "forget"))
		drop(&forgetting);
}

void phone_leave(void)
{
	drop(&ringing);
	drop(&forgetting);
}
