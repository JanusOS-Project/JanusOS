/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief What apps are written with: their state goes out, their events come in.
 *
 * An app publishes the state its page shows with sdk_publish(), and gets the events its page
 * sends, a callback of its own to run, with sdk_wait() or sdk_run(). Callbacks are named by the
 * page, `onTap="tap"`, and found in a table of the app's:
 *
 * @code
 * static void on_tap(const struct sdk_event *e);
 *
 * static const struct sdk_handler handlers[] = {
 *         { "tap", on_tap },
 *         { NULL, NULL },
 * };
 *
 * sdk_run(handlers);
 * @endcode
 *
 * Everything here runs in the app, on its own memory and stack.
 */
#ifndef SDK_SDK_H
#define SDK_SDK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** An event, as a callback gets it; the strings last until the callback returns. */
struct sdk_event {
	/** The callback's name, as the page gives it. */
	const char *callback;
	/** What the page passes it, "" for nothing. */
	const char *user_data;
	/** What happened: an RTM_EVENT_* value of runtime/abi.h. */
	uint32_t code;
};

/** A callback of the app's, under the name its page gives it. */
struct sdk_handler {
	/** The name; NULL ends the table. */
	const char *name;
	/** The callback. */
	void (*fn)(const struct sdk_event *e);
};

/**
 * @brief Publish a new value of one of the app's state topics.
 *
 * @param name The topic's short name, without "<app>/": "main" for "counter/main".
 * @param data The value.
 * @param size Its size, which must be the topic's.
 * @retval RTM_OK     Published.
 * @retval RTM_EINVAL The app has no state topic of that name, or @p size is not its size.
 * @retval RTM_EFAULT @p name or @p data is not the app's memory.
 */
int sdk_publish(const char *name, const void *data, size_t size);

/**
 * @brief Wait for the app's next event, and call its callback.
 *
 * A name the table does not have is logged under the app's name, and the event dropped.
 *
 * @param handlers   The app's callbacks.
 * @param timeout_ms How long to wait: 0 only looks, RTM_FOREVER waits for good.
 * @return 1 if a callback ran, 0 if the event had none, or what the wait call failed with:
 *         RTM_ETIMEOUT if no event came in time, or as the app was suspended; RTM_EINVAL if
 *         the app takes no events.
 */
int sdk_wait(const struct sdk_handler *handlers, uint32_t timeout_ms);

/**
 * @brief Run the app's callbacks as its events come, for good.
 *
 * If the app cannot wait for events at all, that is logged, and the app exits with what the
 * wait call failed with.
 *
 * @param handlers The app's callbacks.
 */
void sdk_run(const struct sdk_handler *handlers);

#ifdef __cplusplus
}
#endif

#endif /* SDK_SDK_H */
