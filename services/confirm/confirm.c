// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Confirming a new JanusOS, see services/confirm.h.
 *
 * JBM runs first at every boot and starts JanusOS from one of its slots, which it
 * leaves in the boot state (boot/state.h's trying), counted as a start that failed until
 * JanusOS says it came up. JanusOS reads which slot it runs from there, on the watch from what the
 * JBM says as it starts it (boot_started_as()), and what the boot record says of it
 * (boot/record.h): confirmed, or on trial. One JBM started from its RAM, or that
 * tools/ramboot loaded, is on trial of no slot. Without a table at 0x0 at all, or, only on the
 * simulator (CONFIG_JANUS_BOOT_BLANK_IS_DEV), with one erased whole, the board is a development
 * board nothing was installed on: confirmed, nothing written.
 *
 * Once the UI has drawn its first frame and JanusOS has stayed up CONFIG_JANUS_BOOT_TRIAL_SETTLE_MS
 * more, it is up: the count of failed starts is cleared, and one on trial writes CONFIRMED for
 * its slot. The first JanusOS confirmed on the watch, whichever slot, then takes the original
 * data for its own: the crash record and the log erased, as they lie over the original sys
 * volume, and /user formatted, then USER_READY appended. A power cut before USER_READY: the next
 * boot, confirmed, erases and formats them all over again.
 *
 * Nothing here writes the ftab: it boots JBM, always. Which JBM that is, by its version, is read
 * from its slot once per start and published, system/boot_manager.
 */
#include "services/confirm.h"
#include "confirm/confirm_hw.h"

#include "boot/boot.h"
#include "boot/jbm.h"
#include "boot/record.h"
#include "boot/select.h"
#include "boot/state.h"
#include "boot/ftab.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "osal/log.h"
#include "osal/osal.h"
#include "services/services.h"

#include <errno.h>
#include <stdatomic.h>
#include <string.h>

LOG_MODULE_DECLARE(boot, CONFIG_JANUS_BOOT_LOG_LEVEL);

/* Only the simulator takes an erased table for a development board's */
#ifdef CONFIG_JANUS_BOOT_BLANK_IS_DEV
#define BLANK_IS_DEV 1
#else
#define BLANK_IS_DEV 0
#endif

#define CONFIRM_THREAD_STACK_SIZE 2048
/* Below the gui, as the boot thread: nothing it does is urgent */
#define CONFIRM_THREAD_PRIORITY 24
/*
 * A UI that has not drawn by then is the recovery view, which never says so (main.c), or was held
 * up for long: on both a client still asks which JBM there is
 */
#define UI_WAIT_MS 10000

enum confirm_state {
	/* Confirmed in the boot record, or a development board */
	STATE_CONFIRMED,
	/* Confirmed, but /user not formatted yet */
	STATE_NEED_USER,
	/* Started by JBM from a slot not confirmed yet, or from none it knows */
	STATE_TRIAL,
};

static enum confirm_state s_state;
/* This boot's JanusOS is confirmed in its slot, at boot or since, for confirm_running_slot() */
static atomic_int s_confirmed;
/* The slot JBM started this JanusOS from, BOOT_TARGET_NONE if none it recorded */
static uint8_t s_slot = BOOT_TARGET_NONE;
static struct boot_rec_state s_rec;
static osal_sem_t s_up;
/* 11 KB, not for a stack: confirm_boot()'s, then the confirmation's thread's */
static struct ftab s_tab;

_Static_assert(BOOT_VERSION_LEN < sizeof(((struct dc_system_boot_manager *)0)->version),
	       "system/boot_manager.version holds the longest version");

bool confirm_boot(void)
{
	struct boot_state bs;
	uint8_t started;
	int rc = ftab_read_effective(&s_tab, NULL);

	/* No ftab partition: a board the boot loader does not start */
	if (rc == -ENOENT ||
	    (BLANK_IS_DEV && rc == -EBADMSG && confirm_hw_table_erased(sizeof(struct ftab)))) {
		s_state = STATE_CONFIRMED;
		LOG_INF("no ftab, as a development board");
		return false;
	}
	if (boot_rec_scan(&s_rec) != 0)
		memset(&s_rec, 0, sizeof(s_rec));
	rc = boot_state_get(&bs);
	if (rc == -ENODEV) {
		/* A board with a boot state that does not read: said, then as without one */
		if (confirm_hw_has_boot_state())
			LOG_ERR("the boot state does not read (%d)", rc);
		/* No boot state, as on mps2: the slot is the one JBM chooses */
		const struct boot_state none = { .trying = BOOT_TARGET_NONE };
		struct boot_pick pick;

		boot_select(&s_rec, &none, CONFIG_JANUS_BOOT_FAIL_LIMIT, &pick);
		bs.trying = pick.start;
		rc = 0;
	}
	/* On the watch, the slot JBM says it started this program as, or none */
	if (rc == 0 && boot_started_as(&started) != -ENOTSUP) {
		if (started == BOOT_TARGET_NONE)
			LOG_INF("started as no slot");
		bs.trying = started;
	}
	if (rc == 0 && (bs.trying == BOOT_TARGET_JANUS_A || bs.trying == BOOT_TARGET_JANUS_B) &&
	    s_rec.slot[bs.trying].image_ok)
		s_slot = bs.trying;
	if (s_slot != BOOT_TARGET_NONE && s_rec.slot[s_slot].confirmed) {
		s_state = s_rec.user_ready ? STATE_CONFIRMED : STATE_NEED_USER;
		atomic_store(&s_confirmed, 1);
		LOG_INF("confirmed, slot %c%s", s_slot == BOOT_TARGET_JANUS_A ? 'A' : 'B',
			s_state == STATE_NEED_USER ? ", /user not formatted yet" : "");
		return s_state == STATE_NEED_USER;
	}
	s_state = STATE_TRIAL;
	/* /user is JanusOS's once one was confirmed; until then, the original, left alone */
	if (s_rec.user_ready) {
		LOG_INF("on trial, slot %c", s_slot == BOOT_TARGET_JANUS_A ? 'A' :
					     s_slot == BOOT_TARGET_JANUS_B ? 'B' :
									     '-');
		return false;
	}
	LOG_INF("on trial, /user left alone");
	return true;
}

/* On the storage thread: /user is JanusOS's, which the record keeps for the boots to come */
static void user_attached(int rc, void *user)
{
	(void)user;
	if (rc != 0) {
		LOG_INF("/user could not be formatted");
		return;
	}
	rc = boot_rec_append(BOOT_REC_USER_READY, BOOT_TARGET_NONE, NULL, NULL, 0, NULL, NULL);
	if (rc != 0) {
		LOG_INF("/user is ready, but the boot record could not say so");
		return;
	}
	LOG_INF("/user ready");
}

/*
 * Take what the watch's own firmware kept its data in for JanusOS's: the crash record and the log,
 * then /user, and USER_READY once all of it is done. A failure leaves USER_READY out,
 * so that the next boot tries it all again.
 */
static void claim_user(void)
{
	/* Until USER_READY they still hold the original sys volume; erased is empty */
	int rc = confirm_hw_sys_erase();

	if (rc != 0) {
		LOG_INF("the crash record and the log could not be erased (%d)", rc);
		return;
	}
	LOG_INF("crash record and log erased");
	if (services_attach_user(user_attached, NULL) != 0)
		LOG_INF("/user could not be attached");
}

/*
 * The JBM beside this program, for the web page and the phone, which compare it with the newest
 * one. Some hundred pages of the flash, one at a time and below all that somebody waits for
 */
static void tell_boot_manager(void)
{
	struct dc_system_boot_manager jbm = { 0 };
	int rc = boot_jbm_version(&s_tab, jbm.version);

	if (dc_publish(&dc_system_boot_manager, &jbm, sizeof(jbm)) != DC_OK)
		LOG_ERR("cannot publish %s", dc_system_boot_manager.name);
	if (rc == 0)
		LOG_INF("beside JBM %s", jbm.version);
	else
		LOG_INF("the version of JBM is not known (%d)", rc);
}

static void confirm_thread_entry(void *param)
{
	bool up;
	int rc;

	(void)param;
	/*
	 * TODO: a link to the phone is part of "up" too; until the Bluetooth host is in, staying up
	 * a while stands in for it, here and on the simulator
	 */
	/* The waits are the gui's, which is watched itself; the flash's write is watched */
	up = osal_sem_wait(s_up, UI_WAIT_MS) == OSAL_OK;
	/* Not before: until the first frame the flash is the UI's, which the user waits for */
	tell_boot_manager();
	if (!up)
		osal_sem_wait(s_up, OSAL_WAIT_FOREVER);
	osal_sleep_ms(CONFIG_JANUS_BOOT_TRIAL_SETTLE_MS);
	(void)osal_wdog_watch();
	rc = boot_state_up();
	if (rc > 0)
		LOG_INF("up, %d failed boots cleared", rc);
	else if (rc < 0 && (rc != -ENODEV || confirm_hw_has_boot_state()))
		LOG_ERR("up, but the failed boots could not be cleared (%d)", rc);

	/* Of a slot JBM recorded: without it, nothing to confirm */
	if (s_state != STATE_TRIAL || s_slot == BOOT_TARGET_NONE)
		return;
	rc = boot_rec_append(BOOT_REC_CONFIRMED, s_slot, NULL, NULL, 0, NULL, NULL);
	if (rc != 0) {
		LOG_INF("not confirmed, the boot record could not be written (%d)", rc);
		return;
	}
	LOG_INF("confirmed slot %c in the boot record", s_slot == BOOT_TARGET_JANUS_A ? 'A' : 'B');
	atomic_store(&s_confirmed, 1);
	/* /user is the first confirmed JanusOS's to take, once */
	if (!s_rec.user_ready)
		claim_user();
}

void confirm_start(void)
{
	if (s_state == STATE_NEED_USER)
		claim_user();
	if (s_state == STATE_TRIAL && s_slot == BOOT_TARGET_NONE)
		LOG_INF("on trial without an image in the boot record, not confirming");
	/* Every boot waits for the UI to be up; a trial confirms itself then */
	s_up = osal_sem_create(0, 1);
	if (s_up == NULL ||
	    osal_thread_create("confirm", confirm_thread_entry, NULL, CONFIRM_THREAD_STACK_SIZE,
			       CONFIRM_THREAD_PRIORITY) == NULL)
		LOG_ERR("cannot start the confirmation");
}

bool confirm_user_ready(void)
{
	return s_rec.user_ready;
}

void confirm_ui_up(void)
{
	if (s_up != NULL)
		osal_sem_post(s_up);
}

uint8_t confirm_running_slot(void)
{
	return atomic_load(&s_confirmed) ? s_slot : BOOT_TARGET_NONE;
}
