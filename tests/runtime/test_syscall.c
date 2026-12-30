// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system call entry, from a kernel thread: the handler, its absence, and blocking in it;
 * and the handler the other groups share.
 */
#include "harness.h"

#include "runtime/isolation/user.h"

uint32_t call_nr;

int call_handler(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	uint8_t buf[16];
	uint32_t v;
	int ret, sum;

	call_nr = nr;
	switch (nr) {
	case CALL_READ:
		if (args[1] > sizeof(buf))
			return RTM_EINVAL;
		ret = rtm_user_copy_from(buf, (const void *)args[0], args[1]);
		if (ret != RTM_OK)
			return ret;
		sum = 0;
		for (size_t i = 0; i < args[1]; i++)
			sum += buf[i];
		return sum;
	case CALL_WRITE:
		v = (uint32_t)args[1];
		return rtm_user_copy_to((void *)args[0], &v, sizeof(v));
	case CALL_ADD:
		return (int)(args[0] + args[1] + args[2] + args[3]);
	case CALL_SLEEP:
		osal_sleep_ms((uint32_t)args[0]);
		return RTM_OK;
	default:
		return RTM_ENOSYS;
	}
}

void test_syscall(void)
{
	uint32_t t0;

	CHECK_EQ(rtm_syscall(CALL_ADD, 1, 2, 3, 4), RTM_ENOSYS);

	rtm_syscall_set_handler(call_handler);
	CHECK_EQ(rtm_syscall(CALL_ADD, 1, 20, 300, 4000), 4321);
	CHECK_EQ(call_nr, CALL_ADD);
	CHECK_EQ(rtm_syscall(99, 0, 0, 0, 0), RTM_ENOSYS);
	CHECK_EQ(call_nr, 99);
	/* The handler runs on the calling thread, which it may block */
	t0 = test_next_tick();
	CHECK_EQ(rtm_syscall(CALL_SLEEP, 10, 0, 0, 0), RTM_OK);
	CHECK_EQ(osal_time_ms() - t0, 10);

	rtm_syscall_set_handler(NULL);
	CHECK_EQ(rtm_syscall(CALL_ADD, 1, 2, 3, 4), RTM_ENOSYS);
}
