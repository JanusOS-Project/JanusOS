/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Apps, as the kernel sees them.
 *
 * An app is one protection domain, the memory its code may touch, and one app thread that runs
 * in it (rtm_thread_create()), at the priority and with the stack every app gets:
 * CONFIG_JANUS_APP_PRIO and CONFIG_JANUS_APP_STACK_SIZE. Its thread reaches the kernel only
 * through the system calls in runtime/abi.h.
 *
 * An app is created, started, and then ends one of four ways: its thread returns, it makes the
 * exit call, the kernel kills it, or its thread faults. Only the first of them counts. Once its
 * thread is reclaimed, its domain is freed and the app is ended; the kernel then deletes it.
 *
 * Only kernel threads create, start, suspend, resume, wait for and delete apps; apps cannot,
 * and neither can interrupts, which may only kill them.
 *
 * An app's data goes through the datacenter, on topics of its own named "<app>/<name>": state
 * topics it publishes, and one event topic, "<app>/ui", that brings it its events, struct
 * rtm_event. Both are in the firmware's topic table, and in the kernel's memory, not the app's.
 * From being created to being ended the app is subscribed to its event topic: its events wait
 * in an inbox of its own in the kernel, CONFIG_JANUS_APP_EVENT_QUEUE_LEN of them, until it takes
 * them. When it is full the oldest goes.
 */
#ifndef RUNTIME_APP_H
#define RUNTIME_APP_H

#include "runtime/abi.h"

#include "datacenter/datacenter.h"
#include "datacenter/fields.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Longest app name kept, with its terminating NUL. */
#define RTM_NAME_MAX 16

/** App handle. */
typedef struct rtm_app *rtm_app_t;

/** A block of memory an app's code may touch, as for rtm_domain_add(). */
struct rtm_block {
	void *start;
	size_t size;
	/** 0, #RTM_MEM_WRITE or #RTM_MEM_EXEC. */
	uint32_t flags;
};

/** What an app is made of. */
struct rtm_app_config {
	/** Its name, for its thread and its log; copied, and cut to #RTM_NAME_MAX - 1 chars. */
	const char *name;
	/**
	 * The blocks of its domain, at most rtm_domain_max_blocks(). Their memory is the
	 * caller's, not copied: it must stay until the app is deleted.
	 */
	const struct rtm_block *blocks;
	int nblocks;
	/** Its thread's entry, and what the entry gets. */
	void (*entry)(void *arg);
	void *arg;
	/**
	 * Its state topics, ntopics of them, each named "<name>/<short name>", the short name
	 * without a '/' and shorter than CONFIG_JANUS_APP_TOPIC_NAME_MAX, and its value no larger
	 * than CONFIG_JANUS_APP_PUBLISH_MAX. Not copied: the array must stay until the app is
	 * deleted.
	 */
	const struct dc_topic *const *topics;
	size_t ntopics;
	/** Its event topic, defined with RTM_APP_EVENTS_DEFINE(); NULL if it takes no events. */
	const struct dc_topic *events;
};

/**
 * @brief Check an app's topics against the rules of struct rtm_app_config, without making the app.
 *
 * For whoever takes a catalog in, to refuse a wrong one before anything of it runs: each state
 * topic is a state, belongs to the app by its name, is there once, and its short name and value
 * are within the limits of the system calls; the event topic is an event of struct rtm_event
 * under the app's name, and not one of the state topics too. Reads only what it is given.
 *
 * @param name   The app's name, not empty.
 * @param topics Its state topics, @p count of them; NULL only for none.
 * @param count  How many.
 * @param events Its event topic, or NULL if it takes no events.
 * @return True if an app may be created with them.
 */
bool rtm_app_topics_valid(const char *name, const struct dc_topic *const *topics, size_t count,
			  const struct dc_topic *events);

/** The fields of struct rtm_event, for its topic. */
extern const struct dc_field rtm_event_fields[3];

/**
 * @brief Define an app's event topic, "<app>/ui".
 *
 * @param id_  C name of the topic.
 * @param app_ The app's name, a string literal.
 */
#define RTM_APP_EVENTS_DEFINE(id_, app_)                                                     \
	DC_EVENT_DEFINE(id_, app_ "/ui", struct rtm_event, CONFIG_JANUS_APP_EVENT_QUEUE_LEN, \
			rtm_event_fields)

/** Where an app is in its life, as the runtime keeps it. */
enum rtm_app_state {
	/** Created, not started. */
	RTM_APP_CREATED,
	/** Started, and none of the ways to end it has happened yet. */
	RTM_APP_RUNNING,
	/** Started and suspended: it gets no CPU until resumed. */
	RTM_APP_SUSPENDED,
	/** Ending: its thread is still to be reclaimed. */
	RTM_APP_ENDING,
	/** Ended: its thread and its domain are gone. */
	RTM_APP_ENDED,
};

/** How an app ended: the first of the ways that happened. */
enum rtm_end_reason {
	/** It has not. */
	RTM_END_NONE,
	/** Its thread returned. */
	RTM_END_RETURNED,
	/** It made the exit call. */
	RTM_END_EXITED,
	/** The kernel killed it. */
	RTM_END_KILLED,
	/** Its thread faulted. */
	RTM_END_FAULT,
};

/**
 * @brief Start the runtime.
 *
 * Gets app threads ready (rtm_thread_init()) and takes over the system call handler, the fault
 * handler and the thread end handler of runtime/isolation, so that apps make the calls of
 * runtime/abi.h. Until it has succeeded, rtm_app_create() fails. Call from a kernel thread once
 * osal_kernel_start() has been called, before the first app is created; calling it again takes
 * the handlers back.
 *
 * @retval RTM_OK     The runtime is ready.
 * @retval RTM_EINVAL The call was made before osal_kernel_start() or not from a kernel thread.
 * @retval RTM_ENOMEM Memory ran out.
 */
int rtm_init(void);

/**
 * @brief Create an app, without running anything of it.
 *
 * @param cfg What it is made of.
 * @return The app, or NULL if @p cfg, its name or its entry is NULL, it has more blocks than a
 *         domain can hold or rtm_domain_add() refuses one, a topic of its is not named after it
 *         or not of the right kind, memory runs out, or the call was made before rtm_init(),
 *         from an interrupt or from an app.
 */
rtm_app_t rtm_app_create(const struct rtm_app_config *cfg);

/**
 * @brief Start an app: create its thread, running its entry.
 *
 * @param app The app.
 * @retval RTM_OK     The app runs.
 * @retval RTM_EINVAL @p app is NULL or has been started before, or the call was made from an
 *                    interrupt or an app.
 * @retval RTM_ENOMEM The thread could not be created; the app stays as it was.
 */
int rtm_app_start(rtm_app_t app);

/**
 * @brief Kill an app.
 *
 * Its thread ends at once, or as its system call returns if it is in one (rtm_thread_kill()); a
 * suspended one ends at once. One waiting for an event (#RTM_CALL_WAIT) stops waiting.
 * Killing an app that has ended, or is ending, does nothing; that includes one whose thread has
 * returned and is still to be reclaimed. Callable from interrupts.
 *
 * @param app The app.
 * @retval RTM_OK     The app is ending, or has ended.
 * @retval RTM_EINVAL @p app is NULL or has not been started, or the call was made from an app.
 */
int rtm_app_kill(rtm_app_t app);

/**
 * @brief Suspend an app: its thread gets no CPU until the app is resumed.
 *
 * A thread in its own code stops at once; one in a system call stops as the call returns, before
 * it gets back to the app's code (rtm_thread_suspend()). One waiting for an event
 * (#RTM_CALL_WAIT) stops waiting: once resumed, it gets #RTM_ETIMEOUT. A suspended app can be
 * killed.
 * Suspending an app that is suspended, ending or ended does nothing.
 *
 * @param app The app.
 * @retval RTM_OK     The app is suspended, or has ended.
 * @retval RTM_EINVAL @p app is NULL or has not been started, or the call was made from an
 *                    interrupt or an app.
 */
int rtm_app_suspend(rtm_app_t app);

/**
 * @brief Resume a suspended app.
 *
 * Its thread goes on where it stopped; one that had not got out of its system call yet does not
 * stop at all. Resuming an app that is running, ending or ended does nothing.
 *
 * @param app The app.
 * @retval RTM_OK     The app runs again, or has ended.
 * @retval RTM_EINVAL @p app is NULL or has not been started, or the call was made from an
 *                    interrupt or an app.
 */
int rtm_app_resume(rtm_app_t app);

/**
 * @brief Wait until an app has ended.
 *
 * @param app        The app.
 * @param timeout_ms How long to wait.
 * @retval RTM_OK       The app has ended.
 * @retval RTM_ETIMEOUT It had not when the timeout expired.
 * @retval RTM_EINVAL   @p app is NULL, or the call was made from an interrupt or an app.
 */
int rtm_app_wait(rtm_app_t app, uint32_t timeout_ms);

/**
 * @brief Get where an app is in its life.
 *
 * @param app The app, not NULL.
 * @return Its state.
 */
enum rtm_app_state rtm_app_state(rtm_app_t app);

/**
 * @brief Tell whether an app still has a thread that can run.
 *
 * At least one of its threads still exists and the app has not begun exiting. A thread that has
 * returned and waits for the reaper is already dead, so this can be false while rtm_app_state()
 * still says running.
 *
 * @param app The app, or NULL.
 * @return True if the app is started, suspended or not, and has a live thread; false for NULL.
 */
bool rtm_app_alive(rtm_app_t app);

/**
 * @brief Get how an app ended.
 *
 * @param app The app, not NULL.
 * @return How it ended, as soon as it is ending; #RTM_END_NONE before.
 */
enum rtm_end_reason rtm_app_end_reason(rtm_app_t app);

/**
 * @brief Get an app's exit code.
 *
 * @param app The app, not NULL.
 * @return What it passed to the exit call if it ended that way, else 0.
 */
int rtm_app_exit_code(rtm_app_t app);

/**
 * @brief Get how many events an app lost because it did not take them in time.
 *
 * @param app The app, not NULL.
 * @return Events dropped so far, by its event topic's queue or its inbox, both full.
 */
uint32_t rtm_app_events_dropped(rtm_app_t app);

/**
 * @brief Get an app's memory, as the block of its domain.
 *
 * The application defines it with janus_app_memory() (runtime/CMakeLists.txt): a partition
 * with all the variables of the app's code.
 *
 * @param app The app's name.
 * @param b   Receives the block.
 * @return true if @p b is filled in; false if the app has no memory of its own: without
 *         userspace, or if its code has no variables.
 */
bool rtm_app_memory(const char *app, struct rtm_block *b);

/**
 * @brief Delete an app.
 *
 * @param app The app.
 * @retval RTM_OK     The app is gone.
 * @retval RTM_EINVAL @p app is NULL, it has started and not ended yet, or the call was made from
 *                    an interrupt or an app.
 */
int rtm_app_delete(rtm_app_t app);

#ifdef __cplusplus
}
#endif

#endif /* RUNTIME_APP_H */
