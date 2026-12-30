/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: message queues.
 */
#ifndef OSAL_QUEUE_H
#define OSAL_QUEUE_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create a message queue of fixed size items.
 *
 * Items are copied by value; send and receive read and write exactly @p item_size bytes.
 *
 * @param item_size Size of one item in bytes.
 * @param capacity  Number of items the queue holds.
 * @return The queue handle, or NULL if an argument is 0 or memory runs out.
 */
osal_queue_t osal_queue_create(size_t item_size, size_t capacity);

/**
 * @brief Delete a message queue.
 *
 * @param q The queue. NULL is ignored.
 */
void osal_queue_delete(osal_queue_t q);

/**
 * @brief Copy an item to the back of a queue.
 *
 * From an interrupt only #OSAL_NO_WAIT is allowed.
 *
 * @param q          The queue.
 * @param item       The item to copy.
 * @param timeout_ms How long to wait for free space.
 * @retval OSAL_OK       The item was queued.
 * @retval OSAL_ETIMEOUT The queue was still full when the timeout expired.
 * @retval OSAL_EINVAL   @p q or @p item is NULL, or the call was made from an interrupt with a
 *                       timeout.
 */
int osal_queue_send(osal_queue_t q, const void *item, uint32_t timeout_ms);

/**
 * @brief Copy the item at the front of a queue out of it.
 *
 * From an interrupt only #OSAL_NO_WAIT is allowed.
 *
 * @param q          The queue.
 * @param item       Receives the item.
 * @param timeout_ms How long to wait for an item.
 * @retval OSAL_OK       An item was received.
 * @retval OSAL_ETIMEOUT The queue was still empty when the timeout expired.
 * @retval OSAL_EINVAL   @p q or @p item is NULL, or the call was made from an interrupt with a
 *                       timeout.
 */
int osal_queue_recv(osal_queue_t q, void *item, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_QUEUE_H */
