/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief What apps and the kernel agree on: the system calls and their error codes.
 *
 * The values never change, so that an app keeps working on a newer kernel: numbers are only
 * added, and once released, adding a call raises #RTM_ABI_VERSION. Nothing has been released
 * yet. The first six error codes have osal's values, so that a result osal gives can be handed
 * on as it is.
 */
#ifndef RUNTIME_ABI_H
#define RUNTIME_ABI_H

#include <stdint.h>

/**
 * Version of this ABI. An app runs on a kernel of the version it was built against, or a later
 * one.
 */
#define RTM_ABI_VERSION 1

/**
 * @name System calls
 *
 * An app makes them with rtm_syscall(number, a0, a1, a2, a3); the arguments each call takes are
 * given as (a0, a1, ...), the rest are ignored. A pointer argument must be to memory the app
 * itself may touch, else the call fails with #RTM_EFAULT. Numbers are never reused.
 * @{
 */
/** (): returns #RTM_ABI_VERSION. */
#define RTM_CALL_VERSION 0
/** (code): ends the app with code; does not return. */
#define RTM_CALL_EXIT 1
/**
 * (text, len): prints len bytes at text as a line under the app's name. More than #RTM_LOG_MAX
 * bytes fail with #RTM_EINVAL.
 */
#define RTM_CALL_LOG 2
/**
 * (name, data, size): publishes size bytes at data as the new value of the app's state topic
 * name, its short name, without the "<app>/" in front. Fails with #RTM_EINVAL if the app has
 * no state topic of that name, or size is not that topic's.
 */
#define RTM_CALL_PUBLISH 3
/**
 * (buf, size, timeout_ms): waits up to timeout_ms for the app's next event and copies it to
 * buf as a struct rtm_event; returns the bytes copied. 0 only looks, #RTM_FOREVER waits for
 * good. Fails with #RTM_EINVAL if the app takes no events or size is smaller than the event,
 * and with #RTM_ETIMEOUT if none came in time, or as the app is suspended or killed; a call
 * cut short by a suspend returns once the app is resumed. buf is checked as an event is copied
 * to it: with #RTM_EFAULT the event stays for the next call.
 */
#define RTM_CALL_WAIT 4
/** @} */

/** A timeout of #RTM_CALL_WAIT that never passes. */
#define RTM_FOREVER UINT32_MAX

/** Longest text #RTM_CALL_LOG takes. */
#define RTM_LOG_MAX 120

/** Success. */
#define RTM_OK 0
/** Generic failure. */
#define RTM_ERROR (-1)
/** The timeout passed before the call could finish. */
#define RTM_ETIMEOUT (-2)
/** Memory ran out. */
#define RTM_ENOMEM (-3)
/** Invalid argument, or a call not allowed where it was made. */
#define RTM_EINVAL (-4)
/** No room left: a full queue or semaphore. */
#define RTM_EFULL (-5)
/** No such system call, or the caller is not an app. */
#define RTM_ENOSYS (-6)
/** A pointer to memory the calling app may not touch. */
#define RTM_EFAULT (-7)

/**
 * @brief An event an app gets: a callback of its own to run, named by its page.
 *
 * The sizes of the two strings are CONFIG_JANUS_APP_EVENT_NAME_MAX and
 * CONFIG_JANUS_APP_EVENT_DATA_MAX, a NUL included; with the latter 0 there is no user data.
 */
struct rtm_event {
	/** The name of the app's callback, as its page gives it. */
	char callback[CONFIG_JANUS_APP_EVENT_NAME_MAX];
	/** What the page passes the callback; "" for nothing. */
	char user_data[CONFIG_JANUS_APP_EVENT_DATA_MAX];
	/** What happened, an RTM_EVENT_* value. */
	uint32_t code;
};

/**
 * @name What happened in an event
 * @{
 */
/** Pressed and released in the same place. */
#define RTM_EVENT_CLICKED 0
/** Pressed. */
#define RTM_EVENT_PRESSED 1
/** Released. */
#define RTM_EVENT_RELEASED 2
/** Held down for a while. */
#define RTM_EVENT_LONG_PRESSED 3
/**
 * User changed a control. user_data is in decimal: a switch's 0 or 1, the index of an options
 * Picker or the signed value of a range one.
 */
#define RTM_EVENT_VALUE_CHANGED 4
/** @} */

#endif /* RUNTIME_ABI_H */
