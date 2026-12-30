/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Who may use the DFU protocol: a client the watch's user has allowed once, by comparing a
 * number, and every message of its encrypted (docs/architecture/link-session.md).
 *
 * This is the state of the session and nothing else: it knows neither Bluetooth nor a screen, and
 * asks whoever runs the link for the time, for random bytes and for the user's answer. As with
 * dfu.h, nothing here takes a lock or blocks, and every call and callback is on one thread at a
 * time, that of dfu_rx_input().
 */
#ifndef DFU_SESSION_H
#define DFU_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @name Who asks, as the client says of itself: for the words on the screen and nothing else */
/** @{ */
#define DFU_SESSION_PAGE 1 /**< A web page. */
#define DFU_SESSION_APP	 2 /**< An app on a phone. */
/** @} */

/** How long the watch's user has to answer, in ms */
#define DFU_SESSION_ASK_MS 29000
/** How long the key stays good after the end of its connection, in s */
#define DFU_SESSION_KEEP_S 600
/** Restarts it stays good over, without a trusted connection between them */
#define DFU_SESSION_RESTARTS 4
/** Bytes of the key */
#define DFU_SESSION_KEY 32
/** Bytes of the record that takes the key over a restart */
#define DFU_SESSION_RECORD 48

/** What the session needs of whoever runs the link. All but moves are required. */
struct dfu_session_ops {
	/** The uptime in ms */
	int64_t (*now)(void *user);
	/** len random bytes fit for keys: 0, or <0, and the client is told "not ready" */
	int (*random)(void *buf, size_t len, void *user);
	/**
	 * The seconds until the user can be asked something, 0 if at once: the watch has one place
	 * for questions, which others use too
	 */
	uint32_t (*wait)(void *user);
	/**
	 * Show number, 0 to 999999, in six digits, and ask whether who (DFU_SESSION_*, or any other
	 * value) may connect: dfu_session_answer(). 0, or <0 if it cannot be asked now.
	 */
	int (*ask)(uint32_t number, uint8_t who, void *user);
	/**
	 * What was asked is over: allowed, or not, as it was refused, nobody answered or the client
	 * went away. Once after each ask() that gave 0.
	 */
	void (*over)(bool allowed, void *user);
	/** The connection is trusted from now on; or it is no more, as it has ended. */
	void (*trusted)(bool trusted, void *user);
	/**
	 * Whether the watch's other program, JBM or JanusOS, is at another Bluetooth address, for a
	 * browser to know that it has to be picked again. NULL if it never is.
	 */
	bool (*moves)(void *user);
	void *user;
};

/**
 * @brief Have a gate, and say who opens it. While the receiver is stopped.
 *
 * Without it no client is trusted. dfu_rx_stop() ends the connection's trust, not this.
 *
 * @param ops The calls; kept. NULL to have none again.
 *
 * @retval 0       Kept.
 * @retval -EINVAL One is missing.
 */
int dfu_session_set(const struct dfu_session_ops *ops);

/**
 * @brief The user's answer to ask().
 *
 * @param number What ask() had.
 * @param allow  Whether the client may connect.
 *
 * @return false, and nothing is done, if this number is not what is asked now: an answer to a
 *         question that is over must not answer the next one.
 */
bool dfu_session_answer(uint32_t number, bool allow);

/**
 * @brief See to the limits that are times.
 *
 * @return The uptime in ms to call it again at, or sooner; INT64_MAX if there is nothing to wait
 *         for. Ask again after each dfu_rx_input() too.
 */
int64_t dfu_session_poll(void);

/**
 * @brief Whether the watch is to end the connection: refused, or too much came that was not sealed
 *        right.
 * @return true if it is, until the client has gone.
 */
bool dfu_session_done(void);

/**
 * @brief Whether this connection's client is the one that was allowed.
 * @return true if it is.
 */
bool dfu_session_trusted(void);

/**
 * @brief Whether the user is being asked now: not a time to end the connection.
 * @return true if so.
 */
bool dfu_session_asking(void);

/**
 * @brief Make a new key for a client that is trusted already, as over an encrypted link of its
 *        own.
 *
 * It takes the place of the key there was, and lasts as long as one whose connection has just
 * ended.
 *
 * @param key Where it goes, for the client.
 *
 * @retval 0      Made.
 * @retval -EIO   There are no random bytes.
 * @retval -EPERM There is no gate.
 */
int dfu_session_new_key(uint8_t key[DFU_SESSION_KEY]);

/**
 * @brief The key for the next program, right before a restart.
 *
 * @param record Where it goes.
 * @param own    Whether JBM is to use its own address, for the next program to know.
 *
 * @return false, and record is all zeros, if there is no key that is good, or it has been through
 *         too many restarts.
 */
bool dfu_session_save(uint8_t record[DFU_SESSION_RECORD], bool own);

/**
 * @brief Take the key the program before left. After dfu_session_set(), before a client can come.
 *
 * @param record The record, which the caller wipes in any case.
 * @param own    Set to what dfu_session_save() was given; false without a record. May be NULL.
 *
 * @return false if it is no record: damaged, or none.
 */
bool dfu_session_restore(const uint8_t record[DFU_SESSION_RECORD], bool *own);

/** @brief Throw the key away. The connection there is stays trusted till it ends. */
void dfu_session_forget(void);

#ifdef __cplusplus
}
#endif

#endif /* DFU_SESSION_H */
