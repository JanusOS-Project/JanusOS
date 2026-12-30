// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * App memory for system call handlers. With userspace, Zephyr's k_usermode_from_copy() and
 * k_usermode_to_copy() check the memory against the MPU setup of the calling thread, which is
 * the app thread the handler runs on.
 */
#include "internal.h"
#include "runtime/isolation/user.h"

#ifdef CONFIG_USERSPACE
#include <zephyr/internal/syscall_handler.h>
#endif

#include <string.h>

int rtm_user_copy_from(void *dst, const void *src, size_t n)
{
#ifdef CONFIG_USERSPACE
	if (n != 0 && rtm_thread_current() != NULL)
		return k_usermode_from_copy(dst, src, n) == 0 ? RTM_OK : RTM_EFAULT;
#endif
	memcpy(dst, src, n);
	return RTM_OK;
}

int rtm_user_copy_to(void *dst, const void *src, size_t n)
{
#ifdef CONFIG_USERSPACE
	if (n != 0 && rtm_thread_current() != NULL)
		return k_usermode_to_copy(dst, src, n) == 0 ? RTM_OK : RTM_EFAULT;
#endif
	memcpy(dst, src, n);
	return RTM_OK;
}

int rtm_user_copy_str(char *dst, const char *src, size_t size)
{
	size_t len;

	if (size == 0)
		return RTM_EINVAL;
#ifdef CONFIG_USERSPACE
	if (rtm_thread_current() != NULL) {
		int err = 0;

		/*
		 * Only finds the end, faults caught, whoever may read it: the copy then checks
		 * that the thread may read the string and its NUL
		 */
		len = k_usermode_string_nlen(src, size, &err);
		if (err != 0)
			return RTM_EFAULT;
		if (len == size)
			return RTM_EINVAL;
		return rtm_user_copy_from(dst, src, len + 1);
	}
#endif
	/* Not strnlen(): not every C library Zephyr builds on declares it */
	for (len = 0; len < size && src[len] != '\0'; len++)
		;
	if (len == size)
		return RTM_EINVAL;
	memcpy(dst, src, len + 1);
	return RTM_OK;
}
