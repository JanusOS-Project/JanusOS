// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system call entry. There is a single Zephyr system call, rtm_zcall (rtm_zcall.h): from
 * user mode rtm_syscall() traps through it; from a kernel thread, and without userspace, it
 * calls the implementation directly.
 */
#include "internal.h"
#include "rtm_zcall.h"
#include "runtime/isolation/syscall.h"

#ifdef CONFIG_USERSPACE
#include <zephyr/internal/syscall_handler.h>
#endif

/* A handler's result goes back to the app as it is, and handlers hand osal's results on */
BUILD_ASSERT(RTM_OK == OSAL_OK && RTM_ERROR == OSAL_ERROR && RTM_ETIMEOUT == OSAL_ETIMEOUT &&
		     RTM_ENOMEM == OSAL_ENOMEM && RTM_EINVAL == OSAL_EINVAL &&
		     RTM_EFULL == OSAL_EFULL,
	     "the error codes apps see must keep osal's values");

static rtm_syscall_handler_t s_syscall_handler;

void rtm_syscall_set_handler(rtm_syscall_handler_t handler)
{
	s_syscall_handler = handler;
}

int rtm_syscall(uint32_t nr, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
	/* Traps into the kernel from user mode, calls z_impl_rtm_zcall() directly otherwise */
	return rtm_zcall(nr, a0, a1, a2, a3);
}

static int dispatch(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	rtm_syscall_handler_t handler = s_syscall_handler;

	if (nr == RTM_ZCALL_EXIT)
		return RTM_ENOSYS;
	return handler != NULL ? handler(nr, args) : RTM_ENOSYS;
}

/*
 * An app thread's call: it is neither killed nor suspended halfway through one, so that a
 * handler never stops while it holds a lock. A kill that comes meanwhile ends the thread on the
 * way out; a suspend stops it there, holding nothing, until it is resumed. The semaphore keeps
 * a resume that comes before the thread waits.
 */
static int app_call(struct rtm_thread *t, uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	k_spinlock_key_t key;
	bool dying, wait;
	int ret;

	if (nr == RTM_ZCALL_EXIT)
		rtm_thread_exit(t);

	key = k_spin_lock(&rtm_lock);
	t->calls++;
	k_spin_unlock(&rtm_lock, key);

	ret = dispatch(nr, args);

	key = k_spin_lock(&rtm_lock);
	dying = --t->calls == 0 && t->killed;
	wait = !dying && t->calls == 0 && t->suspend;
	t->waiting = wait;
	k_spin_unlock(&rtm_lock, key);
	if (dying)
		rtm_thread_exit(t);
	if (wait)
		k_sem_take(&t->resume, K_FOREVER);
	return ret;
}

int z_impl_rtm_zcall(uint32_t nr, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
	const uintptr_t args[RTM_SYSCALL_ARGS] = { a0, a1, a2, a3 };
	struct rtm_thread *t = rtm_thread_current();

	return t != NULL ? app_call(t, nr, args) : dispatch(nr, args);
}

#ifdef CONFIG_USERSPACE
/* The arguments are plain values; checking any pointer among them is the handler's job */
static inline int z_vrfy_rtm_zcall(uint32_t nr, uintptr_t a0, uintptr_t a1, uintptr_t a2,
				   uintptr_t a3)
{
	return z_impl_rtm_zcall(nr, a0, a1, a2, a3);
}
/* The generated entry is not static and has no prototype of its own */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-prototypes"
#include <zephyr/syscalls/rtm_zcall_mrsh.c>
#pragma GCC diagnostic pop
#endif
