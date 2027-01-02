/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Data center: the only data path between apps and services.
 *
 * Everything that travels through the data center is a named topic, declared once in a table
 * that is fixed at build time (datacenter/topics/). A topic is used in one of four ways:
 *
 * - State (#DC_STATE): the latest value of something, such as the battery level. The data
 *   center keeps a copy, anyone may read it, and subscribers are told when it changes. A
 *   subscriber that falls behind only gets the newest value.
 * - Event (#DC_EVENT): something that happened, such as a key press. Every subscriber gets every
 *   event, in order, from a queue of its own; when the queue is full the oldest event is dropped.
 * - Query (#DC_QUERY): data too large or too variable to copy around, such as the text of a
 *   notification. Its owner provides a function that fills the caller's buffer on demand.
 * - Command (#DC_COMMAND): a request for a service to do something, such as ringing the phone.
 *   It runs on the service's thread, and its result comes back to the caller's thread later,
 *   or as #DC_ETIMEOUT if the service does not answer in time.
 *
 * Callbacks never run on the publisher's or caller's thread: each subscription, handler and
 * reply names an executor, and its callbacks run on the thread that drives that executor. A
 * service uses an executor bound to its work queue; the GUI drives its own from its main loop.
 *
 * State and event payloads are plain structs of fixed size, one per topic, described by a field
 * table so that scripts, debug tools and UI bindings can reach each field by name.
 *
 * Nothing here is callable from interrupts.
 */
#ifndef DATACENTER_DATACENTER_H
#define DATACENTER_DATACENTER_H

#include "osal/osal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- common */

/** Success. */
#define DC_OK 0
/** Invalid argument: NULL, a size that does not match the topic, or the wrong kind of topic. */
#define DC_EINVAL (-1)
/** A state topic has never been published, or a query found nothing for the key. */
#define DC_ENODATA (-2)
/** Nobody provides the query or handles the command. */
#define DC_ENOENT (-3)
/** The command handler did not reply within the timeout. */
#define DC_ETIMEOUT (-4)
/** Out of memory. */
#define DC_ENOMEM (-5)
/** The query already has a provider, or the command a handler. */
#define DC_EBUSY (-6)

/** Timeout for dc_call(): wait for the reply however long it takes. */
#define DC_NO_TIMEOUT UINT32_MAX

/** How a topic is used. */
enum dc_kind {
	DC_STATE, /**< Latest value, read and subscribed to. */
	DC_EVENT, /**< Queued to every subscriber, never coalesced. */
	DC_QUERY, /**< Read on demand from a provider. */
	DC_COMMAND, /**< Handled on a service's thread, answered later. */
};

struct dc_field;
struct dc_topic_rt;

/**
 * @brief A topic: name, kind and sizes.
 *
 * Define topics with DC_STATE_DEFINE(), DC_EVENT_DEFINE(), DC_QUERY_DEFINE() and
 * DC_COMMAND_DEFINE(), never by hand.
 */
struct dc_topic {
	/** Unique name, "<domain>/<item>", e.g. "health/hr". */
	const char *name;
	/** How the topic is used. */
	enum dc_kind kind;
	/**
	 * Payload size for state and event topics, key size for queries, argument size for
	 * commands.
	 */
	size_t size;
	/** Result size of a command; 0 for other kinds. */
	size_t reply_size;
	/** Events each subscriber can hold before the oldest is dropped; 0 for other kinds. */
	uint16_t queue_len;
	/**
	 * Fields of the payload, for state and event topics; of the arguments, for a command
	 * defined with DC_COMMAND_DEFINE_FIELDS(), NULL for other commands.
	 */
	const struct dc_field *fields;
	/** Number of entries in @c fields. */
	size_t nfields;
	/**
	 * A set command defined with DC_SET_DEFINE(): its arguments are a uint32_t mask followed by
	 * a value of the state, and @c fields describe that value, bit i of the mask for field i.
	 */
	bool masked;
	/** Runtime state, set up by dc_init(). */
	struct dc_topic_rt **rt;
};

/** Number of elements of an array. */
#define DC_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/**
 * @brief Define a state topic.
 *
 * @param id_     C name of the topic.
 * @param name_   Topic name.
 * @param type_   Payload struct.
 * @param fields_ Array of struct dc_field describing @p type_.
 */
#define DC_STATE_DEFINE(id_, name_, type_, fields_)                      \
	static struct dc_topic_rt *id_##_rt;                             \
	const struct dc_topic id_ = { .name = (name_),                   \
				      .kind = DC_STATE,                  \
				      .size = sizeof(type_),             \
				      .fields = (fields_),               \
				      .nfields = DC_ARRAY_SIZE(fields_), \
				      .rt = &id_##_rt }

/**
 * @brief Define an event topic.
 *
 * @param id_        C name of the topic.
 * @param name_      Topic name.
 * @param type_      Payload struct.
 * @param queue_len_ Events each subscriber can hold, at least 1.
 * @param fields_    Array of struct dc_field describing @p type_.
 */
#define DC_EVENT_DEFINE(id_, name_, type_, queue_len_, fields_)          \
	static struct dc_topic_rt *id_##_rt;                             \
	const struct dc_topic id_ = { .name = (name_),                   \
				      .kind = DC_EVENT,                  \
				      .size = sizeof(type_),             \
				      .queue_len = (queue_len_),         \
				      .fields = (fields_),               \
				      .nfields = DC_ARRAY_SIZE(fields_), \
				      .rt = &id_##_rt }

/**
 * @brief Define a query.
 *
 * @param id_       C name of the query.
 * @param name_     Query name.
 * @param key_size_ Size of the key that selects what to read, 0 for none.
 */
#define DC_QUERY_DEFINE(id_, name_, key_size_)                                          \
	static struct dc_topic_rt *id_##_rt;                                            \
	const struct dc_topic id_ = {                                                   \
		.name = (name_), .kind = DC_QUERY, .size = (key_size_), .rt = &id_##_rt \
	}

/**
 * @brief Define a command.
 *
 * @param id_         C name of the command.
 * @param name_       Command name.
 * @param args_size_  Size of the arguments, 0 for none.
 * @param reply_size_ Size of the result, 0 for a status only.
 */
#define DC_COMMAND_DEFINE(id_, name_, args_size_, reply_size_)     \
	static struct dc_topic_rt *id_##_rt;                       \
	const struct dc_topic id_ = { .name = (name_),             \
				      .kind = DC_COMMAND,          \
				      .size = (args_size_),        \
				      .reply_size = (reply_size_), \
				      .rt = &id_##_rt }

/**
 * @brief Define a command whose arguments are a struct described by a field table.
 *
 * The field table lets scripts and, later, UI bindings fill the arguments by field name.
 *
 * @param id_         C name of the command.
 * @param name_       Command name.
 * @param args_type_  Arguments struct.
 * @param reply_size_ Size of the result, 0 for a status only.
 * @param fields_     Array of struct dc_field describing @p args_type_.
 */
#define DC_COMMAND_DEFINE_FIELDS(id_, name_, args_type_, reply_size_, fields_) \
	static struct dc_topic_rt *id_##_rt;                                   \
	const struct dc_topic id_ = { .name = (name_),                         \
				      .kind = DC_COMMAND,                      \
				      .size = sizeof(args_type_),              \
				      .reply_size = (reply_size_),             \
				      .fields = (fields_),                     \
				      .nfields = DC_ARRAY_SIZE(fields_),       \
				      .rt = &id_##_rt }

/**
 * @brief Size of <tt>struct { uint32_t mask; type_ v; }</tt>, the arguments of a set command.
 *
 * With @p type_ aligned to at most 4 bytes, @c v starts right after the mask and the struct
 * is rounded up to a multiple of 4.
 */
#define DC_SET_ARGS_SIZE(type_) ((sizeof(uint32_t) + sizeof(type_) + 3) / 4 * 4)

/**
 * @brief Define a set command: change some fields of a state.
 *
 * Its arguments are <tt>{ uint32_t mask; type_ v; }</tt>, declared in the domain's header as
 * struct <i>state</i>_set. Bit i of @c mask says field i of @p fields_ is to change, and only
 * those fields of @c v mean anything. Number the fields with an enum and fill @p fields_ with
 * designated initializers, <tt>[DC_DISPLAY_BRIGHTNESS] = DC_FIELD(...)</tt>, so the bits and
 * the table cannot drift apart. The handler merges the marked fields into the current value,
 * so two callers changing different fields do not undo each other.
 *
 * @p fields_ is usually the state's own table: its offsets are into @c v. dc_table_check() allows
 * at most 32 fields, one per bit of the mask; that no field is wider than 4 bytes, so that @c v
 * follows the mask with no padding, is checked at build time.
 *
 * @param id_     C name of the command.
 * @param name_   Command name, a string literal, usually "<domain>/<state>_set".
 * @param type_   The state's payload struct.
 * @param fields_ Array of struct dc_field describing @p type_.
 */
#define DC_SET_DEFINE(id_, name_, type_, fields_)                                                  \
	static struct dc_topic_rt *id_##_rt;                                                       \
	_Static_assert(_Alignof(type_) <= sizeof(uint32_t), name_ ": a field wider than 4 bytes"); \
	const struct dc_topic id_ = { .name = (name_),                                             \
				      .kind = DC_COMMAND,                                          \
				      .size = DC_SET_ARGS_SIZE(type_),                             \
				      .fields = (fields_),                                         \
				      .nfields = DC_ARRAY_SIZE(fields_),                           \
				      .masked = true,                                              \
				      .rt = &id_##_rt }

/** Executor handle. */
typedef struct dc_exec *dc_exec_t;
/** Subscription handle. */
typedef struct dc_sub *dc_sub_t;
/** Command call handle, seen by both the caller and the handler. */
typedef struct dc_call *dc_call_t;

/* ---------------------------------------------------------------- setup */

/**
 * @brief Check a topic table without using it.
 *
 * Names must be unique and non-empty; state and event topics need a payload and a valid field
 * table (known types, sizes that match the type, inside the payload, unique names); events need
 * a queue length of at least 1. A command with a field table must have a valid one for its
 * arguments; other commands have none. A set command (DC_SET_DEFINE()) has at most 32 fields,
 * inside the value that follows its mask.
 *
 * @param table Topics.
 * @param count Number of entries in @p table.
 * @retval DC_OK     The table is valid.
 * @retval DC_EINVAL The table is not; the reason is printed.
 */
int dc_table_check(const struct dc_topic *const *table, size_t count);

/**
 * @brief Set up the data center for a topic table.
 *
 * Call once at startup, after osal_kernel_init() and before any other dc_ call. A topic belongs
 * to the table it was set up with.
 *
 * @param table Topics, usually #dc_topics.
 * @param count Number of entries in @p table.
 * @retval DC_OK     Ready.
 * @retval DC_EINVAL The table failed dc_table_check(), or dc_init() was already called.
 * @retval DC_ENOMEM Out of memory.
 */
int dc_init(const struct dc_topic *const *table, size_t count);

/**
 * @brief Look a topic up by name.
 *
 * Meant for code that only knows the name, such as scripts and UI bindings; C code normally
 * refers to the topic object directly.
 *
 * @param name Topic name.
 * @return The topic, or NULL if no topic has that name.
 */
const struct dc_topic *dc_topic_find(const char *name);

/* ---------------------------------------------------------------- executors */

/**
 * @brief Create an executor driven by its owner.
 *
 * When callbacks become pending, @p kick is called, from any thread, so the owner can wake the
 * thread that calls dc_exec_run(). @p kick must not block and must not call into the data
 * center; it may be called again before dc_exec_run() runs.
 *
 * @param kick Wakes the owner.
 * @param user Passed to @p kick.
 * @return The executor, or NULL if @p kick is NULL, dc_init() was not called or memory runs
 *         out.
 */
dc_exec_t dc_exec_create(void (*kick)(void *user), void *user);

/**
 * @brief Create an executor whose callbacks run on a work queue.
 *
 * @param q The work queue.
 * @return The executor, or NULL if @p q is NULL, dc_init() was not called or memory runs out.
 */
dc_exec_t dc_exec_create_workq(osal_workq_t q);

/**
 * @brief Run every pending callback of an executor on the calling thread.
 *
 * Callbacks that become pending meanwhile also run before this returns. Must not be called from
 * one of the executor's own callbacks, nor from two threads at once.
 *
 * @param ex The executor.
 */
void dc_exec_run(dc_exec_t ex);

/**
 * @brief Run some of an executor's pending callbacks on the calling thread.
 *
 * Like dc_exec_run(), and not callable from where that is not, but it stops at a bound, so that a
 * thread with other work gets back to it. Only for an executor of dc_exec_create(). The bounds
 * are looked at between callbacks: a callback is never cut short, and at least one runs whatever
 * the time.
 *
 * @param ex        The executor.
 * @param limit     Most callbacks to run; 0 for no bound.
 * @param budget_ms Time after which no further callback is begun; 0 for no bound.
 * @return True if callbacks are left: the caller must run another slice, even if nobody kicks the
 *         executor again. False if none is, or @p ex is NULL.
 */
bool dc_exec_run_slice(dc_exec_t ex, unsigned limit, uint32_t budget_ms);

/**
 * @brief Delete an executor that nothing uses any more.
 *
 * An executor is in use while a subscription is on it, while it handles a command (for good:
 * handlers are never removed), and while a call waits for its completion to run on it, until
 * the completion has run or the call is cancelled. Such an executor is not deleted: unsubscribe
 * or cancel first. Its callbacks then have nothing pending, as they all belong to those.
 *
 * It is not deleted either while it is busy: while dc_exec_run() runs on it, from one of its
 * own callbacks too, or while it is being kicked, from a publish on another thread that has
 * not returned yet, or for one made by dc_exec_create_workq(), while its work item is pending
 * or running. That lasts no longer than the run or the publish: call it again then, for
 * instance after osal_sleep_ms(1). Once it has been deleted it is never kicked again, so
 * whatever the kick's user points to may go; the handle is not valid any more.
 *
 * Executors of both kinds may be deleted. Not callable from interrupts.
 *
 * @param ex The executor.
 * @retval DC_OK     It is gone, its memory freed, its work item too.
 * @retval DC_EINVAL @p ex is NULL.
 * @retval DC_EBUSY  It is in use or busy, and stays as it was.
 */
int dc_exec_delete(dc_exec_t ex);

/* ---------------------------------------------------------------- state and events */

/**
 * @brief Publish a new state value or an event.
 *
 * The payload is copied. State subscribers are scheduled to see the new value; each event
 * subscriber gets a copy queued.
 *
 * @param t    A state or event topic.
 * @param data The payload.
 * @param size Size of @p data, which must equal the topic's size.
 * @retval DC_OK     Published.
 * @retval DC_EINVAL @p t or @p data is NULL, @p size is wrong, or @p t is a query or command.
 */
int dc_publish(const struct dc_topic *t, const void *data, size_t size);

/**
 * @brief Read the latest value of a state topic.
 *
 * @param t    A state topic.
 * @param buf  Receives the value.
 * @param size Size of @p buf, which must equal the topic's size.
 * @retval DC_OK      @p buf holds the latest value.
 * @retval DC_ENODATA The topic was never published; @p buf is untouched.
 * @retval DC_EINVAL  @p t or @p buf is NULL, @p size is wrong, or @p t is not a state topic.
 */
int dc_read(const struct dc_topic *t, void *buf, size_t size);

/**
 * @brief Tell whether a state topic has a value, whatever it is.
 *
 * @param t A state topic.
 * @return true if it has been published at least once. false if not, before dc_init(), and if
 *         @p t is NULL, not a state topic or not in the table.
 */
bool dc_has_value(const struct dc_topic *t);

/**
 * @brief Subscription callback.
 *
 * @param t    The topic.
 * @param data The value or event, valid until the callback returns.
 * @param user As given to dc_subscribe().
 */
typedef void (*dc_notify_fn)(const struct dc_topic *t, const void *data, void *user);

/**
 * @brief Subscribe to a state or event topic.
 *
 * Callbacks run on @p ex. For a state topic, a callback is scheduled at once if the topic
 * already has a value, and after every publish; values published before the callback runs are
 * coalesced into the newest one. For an event topic, every event published from now on is
 * delivered, in order.
 *
 * @param t    A state or event topic.
 * @param ex   Executor that runs @p cb.
 * @param cb   Called with each value or event.
 * @param user Passed to @p cb.
 * @return The subscription, or NULL if an argument is NULL, @p t is a query or command, or
 *         memory runs out.
 */
dc_sub_t dc_subscribe(const struct dc_topic *t, dc_exec_t ex, dc_notify_fn cb, void *user);

/**
 * @brief End a subscription.
 *
 * Pending callbacks are dropped. A callback that has already started finishes; a callback may
 * end its own subscription.
 *
 * @param s The subscription. NULL is ignored.
 */
void dc_unsubscribe(dc_sub_t s);

/**
 * @brief Get the number of events a subscription has lost to a full queue.
 *
 * @param s The subscription.
 * @return Events dropped so far; 0 for state topics.
 */
uint32_t dc_sub_dropped(dc_sub_t s);

/* ---------------------------------------------------------------- queries */

/**
 * @brief Query provider.
 *
 * Runs on the caller's thread, so it must be thread safe, and should be quick.
 *
 * @param key  The key, or NULL if the query has none.
 * @param buf  Receives the result.
 * @param size Size of @p buf.
 * @param len  Receives the number of bytes written to @p buf.
 * @param user As given to dc_query_provide().
 * @return #DC_OK, #DC_ENODATA if nothing matches @p key, or another DC_E* code.
 */
typedef int (*dc_query_fn)(const void *key, void *buf, size_t size, size_t *len, void *user);

/**
 * @brief Become the provider of a query.
 *
 * @param q    A query.
 * @param fn   The provider.
 * @param user Passed to @p fn.
 * @retval DC_OK     @p fn now answers @p q.
 * @retval DC_EBUSY  @p q already has a provider.
 * @retval DC_EINVAL @p q or @p fn is NULL, or @p q is not a query.
 */
int dc_query_provide(const struct dc_topic *q, dc_query_fn fn, void *user);

/**
 * @brief Run a query on the calling thread.
 *
 * @param q        A query.
 * @param key      The key, or NULL if the query has none.
 * @param key_size Size of @p key, which must equal the query's key size.
 * @param buf      Receives the result.
 * @param size     Size of @p buf.
 * @param len      Receives the number of bytes written; may be NULL.
 * @retval DC_OK     @p buf holds the result.
 * @retval DC_ENOENT Nobody provides @p q.
 * @retval DC_EINVAL @p q or @p buf is NULL, @p key_size is wrong, or @p q is not a query.
 * @return Otherwise whatever the provider returned.
 */
int dc_query(const struct dc_topic *q, const void *key, size_t key_size, void *buf, size_t size,
	     size_t *len);

/* ---------------------------------------------------------------- commands */

/**
 * @brief Command handler.
 *
 * Runs on the handler's executor. It must call dc_reply() exactly once, now or later from any
 * thread, even when the caller has given up.
 *
 * @param call The call, to pass to dc_reply().
 * @param args The arguments, valid until dc_reply() is called; NULL if the command has none.
 * @param user As given to dc_command_handle().
 */
typedef void (*dc_command_fn)(dc_call_t call, const void *args, void *user);

/**
 * @brief Command completion callback.
 *
 * @param status #DC_OK or the handler's error, #DC_ETIMEOUT if it did not reply in time.
 * @param result The handler's result when @p status is #DC_OK and the command has one, else
 *               NULL. Valid until the callback returns.
 * @param user   As given to dc_call().
 */
typedef void (*dc_done_fn)(int status, const void *result, void *user);

/**
 * @brief Become the handler of a command.
 *
 * @param c    A command.
 * @param ex   Executor that runs @p fn.
 * @param fn   The handler.
 * @param user Passed to @p fn.
 * @retval DC_OK     @p fn now handles @p c.
 * @retval DC_EBUSY  @p c already has a handler.
 * @retval DC_EINVAL An argument is NULL, or @p c is not a command.
 */
int dc_command_handle(const struct dc_topic *c, dc_exec_t ex, dc_command_fn fn, void *user);

/**
 * @brief Send a command.
 *
 * Returns at once; the arguments are copied. When the handler replies, or the timeout expires
 * first, @p done runs on @p reply_ex. A reply that comes after the timeout is dropped.
 *
 * @param c          A command.
 * @param args       The arguments, or NULL if the command has none.
 * @param size       Size of @p args, which must equal the command's argument size.
 * @param reply_ex   Executor that runs @p done; ignored when @p done is NULL.
 * @param done       Called once with the outcome, or NULL to ignore it.
 * @param user       Passed to @p done.
 * @param timeout_ms How long to wait for the reply, or #DC_NO_TIMEOUT.
 * @param out        Receives the call, for dc_call_cancel(); may be NULL. It is valid until
 *                   @p done starts or the call is cancelled.
 * @retval DC_OK     The command is on its way to the handler.
 * @retval DC_ENOENT Nobody handles @p c; @p done is not called.
 * @retval DC_EINVAL @p c is NULL or not a command, @p size is wrong, or @p done is given
 *                   without @p reply_ex.
 * @retval DC_ENOMEM Out of memory.
 */
int dc_call(const struct dc_topic *c, const void *args, size_t size, dc_exec_t reply_ex,
	    dc_done_fn done, void *user, uint32_t timeout_ms, dc_call_t *out);

/**
 * @brief Stop waiting for a command.
 *
 * After this returns, the call's @p done is never called. The handler still runs, or keeps
 * running. Call it on the thread of the call's reply executor, before @p done has started.
 *
 * @param call The call.
 */
void dc_call_cancel(dc_call_t call);

/**
 * @brief Answer a command.
 *
 * Callable from any thread. The result is copied.
 *
 * @param call   The call given to the handler.
 * @param status #DC_OK, or an error for the caller.
 * @param result The result when @p status is #DC_OK and the command has one; NULL otherwise.
 * @retval DC_OK     The reply was delivered, or dropped because the caller stopped waiting.
 * @retval DC_EINVAL @p call is NULL, or @p status is #DC_OK, the command has a result and
 *                   @p result is NULL.
 */
int dc_reply(dc_call_t call, int status, const void *result);

/* ---------------------------------------------------------------- debugging */

/** What dc_foreach() reports about a topic. */
struct dc_topic_info {
	/** The topic. */
	const struct dc_topic *t;
	/** Times published; queries run; commands sent. */
	uint32_t count;
	/** Current subscriptions. */
	uint16_t subscribers;
	/** A state topic has been published at least once. */
	bool has_value;
	/** A query has a provider, or a command a handler. */
	bool provided;
	/** Events dropped across current subscriptions. */
	uint32_t dropped;
};

/**
 * @brief Report every topic, in table order.
 *
 * @param cb   Called once per topic; must not call into the data center.
 * @param user Passed to @p cb.
 */
void dc_foreach(void (*cb)(const struct dc_topic_info *info, void *user), void *user);

/**
 * @brief Format a payload as "field=value field=value ...".
 *
 * @param t    A state or event topic.
 * @param data A payload of @p t.
 * @param buf  Receives the text, always terminated when @p size is not 0.
 * @param size Size of @p buf.
 * @retval DC_OK     The whole payload fitted.
 * @retval DC_EINVAL @p t is a query or command, or an argument is NULL.
 * @retval DC_ENOMEM The text was cut short.
 */
int dc_format(const struct dc_topic *t, const void *data, char *buf, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_DATACENTER_H */
