// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: message queues.
 */
#include "harness.h"

#include <string.h>

#define ITEM_SIZE 7

struct send_job {
	osal_queue_t q;
	uint32_t delay_ms;
};

static void delayed_send(void *arg)
{
	struct send_job *job = arg;
	uint8_t item[ITEM_SIZE] = { 'l', 'a', 't', 'e', 'r', '!', '\0' };

	osal_sleep_ms(job->delay_ms);
	osal_queue_send(job->q, item, OSAL_NO_WAIT);
}

void test_queue(void)
{
	uint8_t item[ITEM_SIZE];
	struct send_job job;
	osal_queue_t q;
	uint32_t t0;

	CHECK(osal_queue_create(0, 3) == NULL);
	CHECK(osal_queue_create(ITEM_SIZE, 0) == NULL);

	q = osal_queue_create(ITEM_SIZE, 3);
	CHECK(q != NULL);

	for (int i = 0; i < 3; i++) {
		memset(item, 'A' + i, sizeof(item));
		CHECK_EQ(osal_queue_send(q, item, OSAL_NO_WAIT), OSAL_OK);
	}
	CHECK_EQ(osal_queue_send(q, item, OSAL_NO_WAIT), OSAL_ETIMEOUT);
	t0 = test_next_tick();
	CHECK_EQ(osal_queue_send(q, item, 15), OSAL_ETIMEOUT);
	CHECK_EQ(osal_time_ms() - t0, 15);

	/* FIFO order, and only item_size bytes are written */
	for (int i = 0; i < 3; i++) {
		uint8_t buf[ITEM_SIZE + 1];

		memset(buf, 0xEE, sizeof(buf));
		CHECK_EQ(osal_queue_recv(q, buf, OSAL_NO_WAIT), OSAL_OK);
		CHECK(buf[0] == 'A' + i && buf[ITEM_SIZE - 1] == 'A' + i);
		CHECK_EQ(buf[ITEM_SIZE], 0xEE);
	}
	CHECK_EQ(osal_queue_recv(q, item, OSAL_NO_WAIT), OSAL_ETIMEOUT);

	/* A blocked receiver wakes when an item arrives */
	job = (struct send_job){ .q = q, .delay_ms = 10 };
	spawn("sender", delayed_send, &job, LOW_PRIO);
	t0 = test_next_tick();
	CHECK_EQ(osal_queue_recv(q, item, 40), OSAL_OK);
	CHECK_EQ(osal_time_ms() - t0, 10);
	CHECK(memcmp(item, "later!", ITEM_SIZE) == 0);

	osal_queue_delete(q);
}
