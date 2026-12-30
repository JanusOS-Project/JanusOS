// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The phone service: the phones that the watch is paired with. The link pairs (link/pairing.h), and
 * says so on its own threads and Bluetooth's; what it has to ask the watch's user is ask.c's, and
 * phone/forget becomes the link's call here, on the system work queue.
 *
 * Bluetooth keeps the bonds itself, with Zephyr's settings, which the storage reads and writes on
 * its own thread (sto_settings_restore()). This service only says when.
 */
#include "phone/phone.h"

#include "core/svc.h"
#include "phone/ask.h"
#include "storage/storage.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/phone.h"
#include "link/client.h"
#include "link/endpoint.h"
#include "link/pairing.h"
#include "osal/log.h"
#include "osal/osal.h"
#ifdef CONFIG_JANUS_BOOT
#include "services/confirm.h"
#endif

#include <stdbool.h>
#include <stdint.h>

LOG_MODULE_DECLARE(svc, CONFIG_JANUS_SVC_LOG_LEVEL);

/* Guards s_forget */
static osal_mutex_t s_lock;
/* A phone/forget not answered yet */
static dc_call_t s_forget;

static osal_work_t s_forgotten_w;
static osal_sem_t s_restored;

/*
 * On the storage thread, which writes there and then: the bonds are out of the flash before the
 * watch says so
 */
static void on_forgotten_stored(int status, void *user)
{
	dc_call_t call;

	(void)user;
	if (status == STO_OK)
		status = sto_kv_flush();
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	call = s_forget;
	s_forget = NULL;
	osal_mutex_unlock(s_lock);
	if (status != STO_OK)
		LOG_WRN("the phones may be known again after a restart, the storage failed");
	if (call != NULL)
		dc_reply(call, status == STO_OK ? DC_OK : DC_ENOENT, NULL);
}

static void forgotten_work(void *arg)
{
	(void)arg;
	/* Nothing is loaded: it is how to get onto the storage thread, behind what was posted */
	if (sto_kv_load("phone", NULL, on_forgotten_stored, NULL) != STO_OK)
		on_forgotten_stored(STO_EIO, NULL);
}

/* ---- the link's calls, on its threads and Bluetooth's */

static const struct ask_from s_pairing = {
	.reply = link_pairing_reply,
	.ms = LINK_PAIRING_MS,
};

static void on_ask(uint32_t number, void *user)
{
	(void)user;
	ask_begin(&s_pairing, number);
}

static void on_over(bool paired, void *user)
{
	(void)user;
	ask_over(paired);
}

static void on_forgotten(void *user)
{
	(void)user;
	osal_work_submit(s_forgotten_w);
}

static void ready(int status, void *user)
{
	(void)status;
	(void)user;
	osal_sem_post(s_restored);
}

/* The bonds were read: whether there is one is the link's to know from then on */
static volatile bool s_read;

static void restored(int status, void *user)
{
	(void)user;
	s_read = status == STO_OK;
	if (status != STO_OK)
		LOG_WRN("no phone is known, the storage failed");
	osal_sem_post(s_restored);
}

static void on_restore(void *user)
{
	(void)user;
	if (sto_settings_restore("bt", restored, NULL) == STO_OK)
		osal_sem_wait(s_restored, OSAL_WAIT_FOREVER);
}

/*
 * Whether a phone has a bond, for JBM to stay away from the address the phone knows. Without the
 * storage there may be one, unless the boot record knows of no /user where it could be
 */
static bool bonds(void)
{
	bool may = false;

#ifdef CONFIG_JANUS_BOOT
	may = confirm_user_ready();
#endif
	return link_known() || (!s_read && may);
}

static const struct link_pairing_ops s_ops = {
	.restore = on_restore,
	.ask = on_ask,
	.over = on_over,
	.forgotten = on_forgotten,
};

void phone_wait_storage(void)
{
	if (sto_kv_load("phone", NULL, ready, NULL) == STO_OK)
		osal_sem_wait(s_restored, OSAL_WAIT_FOREVER);
}

/* ---- the command, on the system work queue */

static void on_forget(dc_call_t call, const void *args, void *user)
{
	bool busy;

	(void)args;
	(void)user;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	busy = s_forget != NULL;
	if (!busy)
		s_forget = call;
	osal_mutex_unlock(s_lock);
	if (busy) {
		dc_reply(call, DC_EBUSY, NULL);
		return;
	}
	if (link_pairing_forget())
		return;
	/* Bluetooth is not up */
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_forget = NULL;
	osal_mutex_unlock(s_lock);
	dc_reply(call, DC_ENOENT, NULL);
}

int phone_start(void)
{
	s_lock = osal_mutex_create();
	s_restored = osal_sem_create(0, 1);
	s_forgotten_w = osal_work_create(svc_system_q(), forgotten_work, NULL);
	if (s_lock == NULL || s_restored == NULL || s_forgotten_w == NULL ||
	    dc_command_handle(&dc_phone_forget, svc_system_ex(), on_forget, NULL) != DC_OK) {
		LOG_ERR("cannot start the phone service");
		return -1;
	}
	link_pairing_set(&s_ops, NULL);
	link_moves_set(bonds);
	return 0;
}
