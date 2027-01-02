// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Starting the services: the storage subsystem first, then the system work queue, which every
 * service runs on, and the services themselves. And waiting at boot until those that load
 * values from storage have published them, and at the end until those that store something first
 * have done so.
 */
#include "services/services.h"

#include "core/svc.h"
#ifdef CONFIG_JANUS_HEART
#include "health/heart_hw.h"
#endif
#ifdef CONFIG_JANUS_WEBLINK
#include "phone/ask.h"
#endif
#ifdef CONFIG_JANUS_COMPANION
#include "phone/phone.h"
#endif
#ifdef CONFIG_JANUS_RECORD
#include "record/record.h"
#endif
#include "storage/storage.h"

#ifdef CONFIG_JANUS_COMPANION_SERVICE
#include "companion/companion.h"
#endif
#include "datacenter/datacenter.h"
#include "osal/osal.h"
#include "osal/log.h"

#include <stdbool.h>
#include <stdint.h>

LOG_MODULE_DECLARE(svc, CONFIG_JANUS_SVC_LOG_LEVEL);

/*
 * The longest a restart waits for the services, svc_stopping(); storing takes far less. And how
 * much longer another thread waits for that, as the queue may be at something else first.
 */
#define STOP_WAIT_MS  1000
#define STOP_QUEUE_MS 100
/*
 * And after them the link: a second is what the companion has for its last words, and the rest for
 * the phone to hear that the connection ends
 */
#ifdef CONFIG_JANUS_COMPANION
#define STOP_LINK_MS 1200
#else
#define STOP_LINK_MS 0
#endif

static osal_workq_t s_q;
static dc_exec_t s_ex;

/* Guards the list and its members' done, and runs their publish and defaults */
static osal_mutex_t s_boot_lock;
static struct svc_boot *s_boot;
/* Posted as each one is loaded */
static osal_sem_t s_boot_sem;

osal_workq_t svc_system_q(void)
{
	return s_q;
}

dc_exec_t svc_system_ex(void)
{
	return s_ex;
}

void svc_boot_hold(struct svc_boot *b)
{
	osal_mutex_lock(s_boot_lock, OSAL_WAIT_FOREVER);
	b->done = false;
	b->next = s_boot;
	s_boot = b;
	osal_mutex_unlock(s_boot_lock);
}

void svc_boot_loaded(struct svc_boot *b, void (*publish)(void *arg), void *arg)
{
	osal_mutex_lock(s_boot_lock, OSAL_WAIT_FOREVER);
	publish(arg);
	b->done = true;
	osal_mutex_unlock(s_boot_lock);
	osal_sem_post(s_boot_sem);
}

/* Whether every one held is loaded. s_boot_lock held. */
static bool all_loaded(void)
{
	for (struct svc_boot *b = s_boot; b != NULL; b = b->next) {
		if (!b->done)
			return false;
	}
	return true;
}

/*
 * s_boot_sem counts the loads, not the waits: a post may be left over from a load that was
 * seen already, so the list is checked again after every wake.
 */
int services_wait_ready(uint32_t timeout_ms)
{
	uint32_t start = osal_time_ms();
	uint32_t waited;
	bool ready;

	for (;;) {
		osal_mutex_lock(s_boot_lock, OSAL_WAIT_FOREVER);
		ready = all_loaded();
		osal_mutex_unlock(s_boot_lock);
		if (ready) {
			/*
			 * For the firmware's tests, which check that the UI starts after this line
			 */
			LOG_INF("ready at %u ms", (unsigned int)osal_time_ms());
			return 0;
		}
		waited = osal_time_ms() - start;
		if (waited >= timeout_ms)
			break;
		osal_sem_wait(s_boot_sem, timeout_ms - waited);
	}

	/* Late: the defaults, under the lock, so that a load that ends now comes after them */
	osal_mutex_lock(s_boot_lock, OSAL_WAIT_FOREVER);
	for (struct svc_boot *b = s_boot; b != NULL; b = b->next) {
		if (b->done)
			continue;
		LOG_INF("%s not loaded after %u ms, starting with defaults", b->name,
			(unsigned int)timeout_ms);
		b->defaults();
	}
	ready = all_loaded();
	osal_mutex_unlock(s_boot_lock);
	return ready ? 0 : -1;
}

static void (*s_attach_done)(int rc, void *user);

static void attached(int status, void *user)
{
	s_attach_done(status == STO_OK ? 0 : -1, user);
}

/* Only once a boot: sto_user_attach() turns a second call down before s_attach_done is used */
int services_attach_user(void (*done)(int rc, void *user), void *user)
{
	if (done == NULL || s_attach_done != NULL)
		return -1;
	s_attach_done = done;
	if (sto_user_attach(attached, user) != STO_OK) {
		s_attach_done = NULL;
		return -1;
	}
	return 0;
}

#if defined(CONFIG_JANUS_USAGE_SAVE) || defined(CONFIG_JANUS_HEALTH_HISTORY_SAVE) || \
	defined(CONFIG_JANUS_COMPANION) || defined(CONFIG_JANUS_RECORD) ||           \
	defined(CONFIG_JANUS_HEART)
static osal_work_t s_stop_w;
static osal_sem_t s_stopped;

#if defined(CONFIG_JANUS_USAGE_SAVE) || defined(CONFIG_JANUS_HEALTH_HISTORY_SAVE) || \
	defined(CONFIG_JANUS_RECORD)
/* What is left of STOP_WAIT_MS, which the services share, since start */
static uint32_t stop_left(uint32_t start)
{
	uint32_t waited = osal_time_ms() - start;

	return waited < STOP_WAIT_MS ? STOP_WAIT_MS - waited : 0;
}

/* The user's data first: a flash that takes too long for one takes too long for the next */
static void stop_store(void)
{
	uint32_t start = osal_time_ms();

#ifdef CONFIG_JANUS_HEALTH_HISTORY_SAVE
	activity_stopping(stop_left(start));
#endif
#ifdef CONFIG_JANUS_USAGE_SAVE
	usage_service_stopping(stop_left(start));
#endif
#ifdef CONFIG_JANUS_RECORD
	record_service_stopping(stop_left(start));
#endif
}
#else
static void stop_store(void)
{
}
#endif

void svc_stopping(void)
{
#ifdef CONFIG_JANUS_HEART
	/* A restart does not reset the sensor, whose light would stay on */
	heart_hw_stop();
#endif
	stop_store();
#ifdef CONFIG_JANUS_COMPANION
	/* Last, so that a phone that keeps us waiting costs no data */
	weblink_stopping(STOP_LINK_MS);
#endif
}

static void stop_work(void *arg)
{
	(void)arg;
	svc_stopping();
	osal_sem_post(s_stopped);
}

/* s_stopped may have the post of a call before that gave up on it */
void services_stopping(void)
{
	(void)osal_sem_wait(s_stopped, OSAL_NO_WAIT);
	osal_work_submit(s_stop_w);
	(void)osal_sem_wait(s_stopped, STOP_WAIT_MS + STOP_LINK_MS + STOP_QUEUE_MS);
}

static int stop_start(void)
{
	s_stopped = osal_sem_create(0, 1);
	s_stop_w = osal_work_create(s_q, stop_work, NULL);
	return s_stopped != NULL && s_stop_w != NULL ? 0 : -1;
}
#else
/* No service of this build has anything to do before a restart */
void svc_stopping(void)
{
}

void services_stopping(void)
{
}

static int stop_start(void)
{
	return 0;
}
#endif

int services_start(bool user_later)
{
	s_boot_lock = osal_mutex_create();
	s_boot_sem = osal_sem_create(0, 65535);
	if (s_boot_lock == NULL || s_boot_sem == NULL) {
		LOG_INF("out of memory");
		return -1;
	}
	if (storage_start(user_later) != STO_OK)
		return -1;
	s_q = osal_workq_create("system", CONFIG_JANUS_SVC_SYSTEM_STACK_SIZE,
				CONFIG_JANUS_SVC_SYSTEM_PRIO);
	s_ex = s_q != NULL ? dc_exec_create_workq(s_q) : NULL;
	if (s_ex == NULL || stop_start() != 0) {
		LOG_ERR("cannot make the system work queue");
		return -1;
	}
	/* The services come in here, each through its *_start(); none waits for another */
	if (device_start() != 0)
		return -1;
	if (time_start() != 0)
		return -1;
	if (settings_start() != 0)
		return -1;
	if (power_start() != 0)
		return -1;
	if (power_profile_start() != 0)
		return -1;
	/* After the profile, with no boot hold: it reads screen and battery at each request */
	if (haptics_start() != 0)
		return -1;
	/* Before health, whose alerts ask it whether they may come */
	if (quiet_start() != 0)
		return -1;
#ifdef CONFIG_JANUS_RECORD
	/* Before health, whose samples it is told */
	if (record_service_start() != 0)
		LOG_ERR("nothing is recorded");
#endif
	if (health_start() != 0)
		return -1;
	if (reboot_start() != 0)
		return -1;
#ifdef CONFIG_JANUS_USAGE
	if (usage_service_start() != 0)
		return -1;
#endif
#ifdef CONFIG_JANUS_WEBLINK
	/* Before the link comes up: without it nobody is let in */
	if (ask_start() != 0)
		return -1;
#endif
#ifdef CONFIG_JANUS_COMPANION
	/* Before the link comes up, which asks it for the bonds */
	if (phone_start() != 0)
		return -1;
#endif
#ifdef CONFIG_JANUS_COMPANION_SERVICE
	/* Before the link comes up, so that it hears of the first phone; without it, no phone */
	companion_service_start();
#endif
#ifdef CONFIG_JANUS_WEBLINK
	if (weblink_start() != 0)
		return -1;
#endif
	return 0;
}
