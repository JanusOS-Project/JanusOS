// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: the watchdog, and the threads it watches. The supervisor is a
 * cooperative thread, above every thread of osal's, that checks the nearest deadline. It feeds
 * the devicetree's watchdog0 while no watched thread is late, and once one is, says which and
 * stops for the watchdog reset. Without watchdog0, the supervisor resets the board itself.
 */
#include "internal.h"

#include "osal/wdog.h"

#include "wdog_device.h"
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>

LOG_MODULE_REGISTER(watchdog, CONFIG_JANUS_WATCHDOG_LOG_LEVEL);

/* A newly active client has at least CHECK_MS. Feed by half the
 * hardware timeout, even when all clients have opted out. */
#define LOOK_MS		 MIN(CONFIG_JANUS_WDT_CHECK_MS, CONFIG_JANUS_WDT_TIMEOUT_MS / 2)
#define SUPERVISOR_STACK 2048
#define SUPERVISOR_PRIO	 K_PRIO_COOP(CONFIG_NUM_COOP_PRIORITIES - 1)

BUILD_ASSERT(CONFIG_JANUS_WDT_CHECK_MS + CONFIG_JANUS_WDT_CHECK_MS / 4 <
		     CONFIG_JANUS_WDT_TIMEOUT_MS,
	     "a thread late by CONFIG_JANUS_WDT_CHECK_MS must be found before the watchdog resets "
	     "the board for want of a feed");

/*
 * A thread watched; tid NULL for a free slot. Late once it has not checked in for wait_ms, or
 * CONFIG_JANUS_WDT_CHECK_MS for 0. Under s_lock
 */
struct watched {
	k_tid_t tid;
	uint32_t last_ms;
	uint32_t wait_ms;
	bool idle;
};

static struct watched s_watched[CONFIG_JANUS_WDT_THREADS];
static struct k_spinlock s_lock;
static K_SEM_DEFINE(s_recheck, 0, 1);
static K_THREAD_STACK_DEFINE(s_stack, SUPERVISOR_STACK);
static struct k_thread s_thread;
static bool s_started;
static void (*s_on_late)(void *thread, const char *name);
#if HAS_WDT
static bool s_hardware;
#endif

#if HAS_WDT && WDT_IDLE_MS > 0
/* Mark the long wait under the same lock as client transitions. A client
 * that starts during reconfiguration leaves a pending recheck. */
static bool s_relaxed;
static bool s_rejected;
static uint32_t s_activity;
/* An errand is work that ends a quiet LOOK_MS. For LOOK_MS from its start the
 * long wait returns with the last client, not with another look. */
static bool s_errand;
static uint32_t s_errand_ms;
#endif

#ifdef CONFIG_JANUS_WDT_STATS
static struct osal_wdog_stats s_stats;
static uint32_t s_previous;

void osal_wdog_stats(struct osal_wdog_stats *out)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	*out = s_stats;
	k_spin_unlock(&s_lock, key);
}
#endif

/* Under s_lock: the calling thread's slot, or NULL */
static struct watched *mine(void)
{
	k_tid_t me = k_current_get();

	for (size_t i = 0; i < ARRAY_SIZE(s_watched); i++) {
		if (s_watched[i].tid == me)
			return &s_watched[i];
	}
	return NULL;
}

#if HAS_WDT && WDT_IDLE_MS > 0
/* Under s_lock: no thread watched has work */
static bool all_idle(void)
{
	bool seen = false;

	for (size_t i = 0; i < ARRAY_SIZE(s_watched); i++) {
		if (s_watched[i].tid == NULL)
			continue;
		if (!s_watched[i].idle)
			return false;
		seen = true;
	}
	return seen;
}

/* Under s_lock: the milliseconds until all have been idle long enough for the long wait */
static uint32_t quiet_in(uint32_t now)
{
	uint32_t quiet = now - s_activity;

	if (s_errand && now - s_errand_ms >= LOOK_MS)
		s_errand = false;
	return s_errand || quiet >= LOOK_MS ? 0 : LOOK_MS - quiet;
}
#endif

/* Called under s_lock. Wake a long check before the client starts work. */
static bool active(struct watched *w, uint32_t wait_ms)
{
	bool notify = wait_ms && wait_ms < LOOK_MS;

	w->last_ms = k_uptime_get_32();
	w->wait_ms = wait_ms;
	w->idle = false;
#if HAS_WDT && WDT_IDLE_MS > 0
	if (s_relaxed && w->last_ms - s_activity >= LOOK_MS) {
		s_errand = true;
		s_errand_ms = w->last_ms;
	}
	s_activity = w->last_ms;
	notify |= s_relaxed;
#endif
	return notify;
}

int osal_wdog_watch(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	struct watched *w = mine();
	bool notify = false;

	for (size_t i = 0; w == NULL && i < ARRAY_SIZE(s_watched); i++) {
		if (s_watched[i].tid == NULL)
			w = &s_watched[i];
	}
	if (w != NULL) {
		w->tid = k_current_get();
		notify = active(w, 0);
	}
	k_spin_unlock(&s_lock, key);
	if (w == NULL) {
		LOG_ERR("%s: no room to watch it", k_thread_name_get(k_current_get()));
		return OSAL_ENOMEM;
	}
	if (notify)
		k_sem_give(&s_recheck);
	return OSAL_OK;
}

void osal_wdog_feed(void)
{
	osal_wdog_wait(0);
}

void osal_wdog_wait(uint32_t ms)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	struct watched *w = mine();
	bool notify = w && active(w, ms);

	k_spin_unlock(&s_lock, key);
	if (notify)
		k_sem_give(&s_recheck);
}

void osal_wdog_idle(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	struct watched *w = mine();
	bool notify = false;

	if (w != NULL && !w->idle) {
		w->idle = true;
#if HAS_WDT && WDT_IDLE_MS > 0
		s_activity = k_uptime_get_32();
		notify = s_hardware && !s_rejected && all_idle() && quiet_in(s_activity) == 0;
#endif
	}
	k_spin_unlock(&s_lock, key);
	if (notify)
		k_sem_give(&s_recheck);
}

void osal_wdog_unwatch(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	struct watched *w = mine();

	if (w != NULL)
		w->tid = NULL;
	k_spin_unlock(&s_lock, key);
}

void osal_wdog_on_late(void (*fn)(void *thread, const char *name))
{
	s_on_late = fn;
}

/* The thread watched that is late, and by how much; NULL if none is */
static k_tid_t late(uint32_t *by_ms, uint32_t *next_ms, bool *idle)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	uint32_t now = k_uptime_get_32();
	k_tid_t tid = NULL;

	for (size_t i = 0; tid == NULL && i < ARRAY_SIZE(s_watched); i++) {
		const struct watched *w = &s_watched[i];
		uint32_t limit = w->wait_ms != 0 ? w->wait_ms : CONFIG_JANUS_WDT_CHECK_MS;
		uint32_t elapsed = now - w->last_ms;

		if (w->tid == NULL || w->idle)
			continue;
		if (elapsed > limit) {
			tid = w->tid;
			*by_ms = elapsed;
		} else if (limit - elapsed < *next_ms) {
			/* Equality is still on time. */
			*next_ms = limit - elapsed + 1;
		}
	}
	*idle = false;
#if HAS_WDT && WDT_IDLE_MS > 0
	if (s_hardware && !s_rejected && all_idle()) {
		uint32_t wait = quiet_in(now);

		*idle = wait == 0;
		if (!*idle)
			*next_ms = wait;
	}
	s_relaxed = *idle;
#endif
	k_spin_unlock(&s_lock, key);
	return tid;
}

static void reset(void)
{
#if HAS_WDT
	if (s_hardware) {
		/* No more feeds: the watchdog resets the board, as it would a hang of all */
		for (;;)
			k_sleep(K_FOREVER);
	}
#endif
	sys_reboot(SYS_REBOOT_COLD);
}

/* A failed long install latches the ordinary schedule for this boot.
 * No error path may leave a live client on a longer deadline. */
static uint32_t refresh(bool idle, bool signalled)
{
	uint32_t timeout = 0;

#if HAS_WDT
	if (s_hardware) {
		timeout = osalz_wdt_update(idle);
		if (!timeout) {
			LOG_ERR("watchdog protection lost");
			sys_reboot(SYS_REBOOT_COLD);
		}
	}
#endif
#if HAS_WDT && WDT_IDLE_MS > 0
	if (idle && timeout != WDT_IDLE_MS) {
		k_spinlock_key_t key = k_spin_lock(&s_lock);

		s_rejected = true;
		s_relaxed = false;
		k_spin_unlock(&s_lock, key);
		LOG_WRN("retaining active watchdog timeout");
	}
#endif
#ifdef CONFIG_JANUS_WDT_STATS
	{
		k_spinlock_key_t key = k_spin_lock(&s_lock);
		uint32_t now = k_uptime_get_32();
		bool extended = timeout > CONFIG_JANUS_WDT_TIMEOUT_MS;
		bool previous = s_stats.timeout_ms > CONFIG_JANUS_WDT_TIMEOUT_MS;

		s_stats.checks++;
		s_stats.signalled += signalled;
		s_stats.longest_ms = MAX(s_stats.longest_ms, now - s_previous);
		s_stats.idle_entries += extended && !previous;
		s_stats.restores += previous && !extended;
		s_stats.errors += idle && !extended;
		s_stats.timeout_ms = timeout;
		s_previous = now;
		k_spin_unlock(&s_lock, key);
	}
#else
	ARG_UNUSED(signalled);
	ARG_UNUSED(idle);
#endif
	return timeout;
}

static void supervise(void *p1, void *p2, void *p3)
{
	uint32_t delay = LOOK_MS;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	for (;;) {
		uint32_t by_ms = 0;
		bool signalled = k_sem_take(&s_recheck, K_MSEC(delay)) == 0;
		bool idle;
		k_tid_t tid;

		delay = LOOK_MS;
		tid = late(&by_ms, &delay, &idle);
		if (tid == NULL) {
			uint32_t timeout = refresh(idle, signalled);

			if (timeout > CONFIG_JANUS_WDT_TIMEOUT_MS)
				delay = timeout / 2;
			continue;
		}
		LOG_ERR("%s has not checked in for %u ms: the board resets", k_thread_name_get(tid),
			(unsigned int)by_ms);
		if (s_on_late != NULL)
			s_on_late(tid, k_thread_name_get(tid));
		reset();
	}
}

int osal_wdog_start(void)
{
	if (s_started)
		return OSAL_OK;
#if HAS_WDT
	s_hardware = osalz_wdt_start();
#endif
#ifdef CONFIG_JANUS_WDT_STATS
	s_previous = k_uptime_get_32();
#if HAS_WDT
	s_stats.timeout_ms = s_hardware ? CONFIG_JANUS_WDT_TIMEOUT_MS : 0;
#endif
#endif
	k_thread_create(&s_thread, s_stack, K_THREAD_STACK_SIZEOF(s_stack), supervise, NULL, NULL,
			NULL, SUPERVISOR_PRIO, 0, K_NO_WAIT);
	k_thread_name_set(&s_thread, "watchdog");
	s_started = true;
	LOG_INF("watching the threads, each to check in every %u ms",
		(unsigned int)CONFIG_JANUS_WDT_CHECK_MS);
	return OSAL_OK;
}
