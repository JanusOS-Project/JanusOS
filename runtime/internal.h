/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of runtime outside isolation/ share. Private to runtime; nothing of Zephyr's.
 *
 * One lock, osal_irq_lock(), guards the list of apps and each app's state, end and threads:
 * faults and interrupts change them too. Nothing that blocks is called under it.
 */
#ifndef RUNTIME_INTERNAL_H
#define RUNTIME_INTERNAL_H

#include "runtime/abi.h"
#include "runtime/app.h"
#include "runtime/isolation/domain.h"
#include "runtime/isolation/syscall.h"
#include "runtime/isolation/thread.h"

#include "osal/osal.h"

/* Most threads an app has: one, until apps get more of their own */
#define RTM_APP_THREADS 1

/* A thread slot taken while its thread is being created */
#define SLOT_RESERVED ((rtm_thread_t)1)

struct rtm_app {
	struct rtm_app *next;
	char name[RTM_NAME_MAX];
	/*
	 * NULL once the app has ended, so that a new domain at the same address is not taken for it
	 */
	rtm_domain_t domain;
	/* Bit 0 is set once the app has ended, and stays */
	osal_event_t ended;
	void (*entry)(void *arg);
	void *arg;
	/* The fields below change under the lock */
	enum rtm_app_state state;
	enum rtm_end_reason reason;
	int code;
	/* Its threads that have not been reclaimed, or SLOT_RESERVED while one is being created */
	rtm_thread_t threads[RTM_APP_THREADS];
	int nthreads;
	/* Its state topics, the caller's array */
	const struct dc_topic *const *topics;
	size_t ntopics;
	/* What it publishes is copied here first, CONFIG_JANUS_APP_PUBLISH_MAX bytes */
	void *publish;
	/*
	 * Its events, if it has an event topic. The subscription runs on exec, an executor of the
	 * app's own, which only the app's thread runs, so only that thread touches the inbox: no
	 * lock. The executor's kick posts wake; both go once the app's thread is gone.
	 */
	const struct dc_topic *events;
	dc_exec_t exec;
	osal_sem_t wake;
	dc_sub_t sub;
	/* CONFIG_JANUS_APP_EVENT_QUEUE_LEN of them, count from head on, wrapping */
	struct rtm_event *inbox;
	uint32_t head;
	uint32_t count;
	uint32_t dropped;
};

/* app.c */
struct rtm_app *rtm_app_current(void);
/* Under the lock: the app ends, the way given, unless it is ending already */
void rtm_app_end_locked(struct rtm_app *app, enum rtm_end_reason reason, int code,
			rtm_thread_t spare);

/* events.c */
int rtm_events_open(struct rtm_app *app);
/* Drop what is left of them; the app's thread is gone, or never was */
void rtm_events_close(struct rtm_app *app);
/* Under the lock, any context: the app is being suspended or ended, so it stops waiting */
void rtm_events_wake_locked(struct rtm_app *app);
/* The app's wait call, on its thread */
int rtm_events_wait(struct rtm_app *app, void *buf, size_t size, uint32_t timeout_ms);

/* calls.c: isolation's system call handler */
int rtm_calls_dispatch(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS]);

#endif /* RUNTIME_INTERNAL_H */
