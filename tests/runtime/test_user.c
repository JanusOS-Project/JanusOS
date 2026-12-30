// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * App memory in system calls: an app thread hands the kernel its own memory, which goes, and
 * the kernel's, which fails where domains are enforced and goes where they are not; and the
 * same for strings.
 */
#include "harness.h"

#include "runtime/isolation/domain.h"
#include "runtime/isolation/thread.h"
#include "runtime/isolation/user.h"

#include <string.h>

struct copy_block {
	uint8_t bytes[4];
	uint32_t written;
	uint32_t done;
	/* What the calls that hand the kernel memory returned */
	int32_t read_own, read_kernel, write_own, write_kernel;
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

static struct copy_block s_copy;
/* Kernel memory an app thread hands to the kernel, as if it were its own */
static uint32_t s_kernel_word = 0x01010101;

/* Runs as an app thread: hands the kernel its own memory, then the kernel's */
static void user_copy_entry(void *arg)
{
	struct copy_block *b = arg;

	b->bytes[0] = 1;
	b->bytes[1] = 2;
	b->bytes[2] = 3;
	b->bytes[3] = 4;
	b->read_own = rtm_syscall(CALL_READ, (uintptr_t)b->bytes, sizeof(b->bytes), 0, 0);
	b->read_kernel = rtm_syscall(CALL_READ, (uintptr_t)&s_kernel_word, 4, 0, 0);
	b->write_own = rtm_syscall(CALL_WRITE, (uintptr_t)&b->written, 0x1234, 0, 0);
	b->write_kernel = rtm_syscall(CALL_WRITE, (uintptr_t)&s_kernel_word, 0, 0, 0);
	b->done = 1;
}

void test_user_copy(void)
{
	bool enforced = rtm_domain_enforced();
	uint32_t word = 0x02020202;
	rtm_domain_t d;

	memset(&s_copy, 0, sizeof(s_copy));
	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;
	CHECK_EQ(rtm_domain_add(d, &s_copy, sizeof(s_copy), RTM_MEM_WRITE), RTM_OK);
	rtm_syscall_set_handler(call_handler);

	/* From a kernel thread any memory goes */
	CHECK_EQ(rtm_syscall(CALL_READ, (uintptr_t)&word, sizeof(word), 0, 0), 8);
	CHECK_EQ(rtm_syscall(CALL_WRITE, (uintptr_t)&word, 7, 0, 0), RTM_OK);
	CHECK_EQ(word, 7);

	CHECK(rtm_thread_create(d, "user", user_copy_entry, &s_copy, STACK_SIZE, HIGH_PRIO) !=
	      NULL);
	CHECK_EQ(s_copy.done, 1);
	CHECK_EQ(s_copy.read_own, 10);
	CHECK_EQ(s_copy.write_own, RTM_OK);
	CHECK_EQ(s_copy.written, 0x1234);
	/* Where nothing is enforced the kernel's memory is the thread's as well */
	CHECK_EQ(s_copy.read_kernel, enforced ? RTM_EFAULT : 4);
	CHECK_EQ(s_copy.write_kernel, enforced ? RTM_EFAULT : RTM_OK);
	CHECK_EQ(s_kernel_word, enforced ? 0x01010101 : 0);

	osal_sleep_ms(1);
	CHECK_EQ(rtm_domain_delete(d), RTM_OK);
	rtm_syscall_set_handler(NULL);
}

/* The only call of str_handler(): copies the string at its first argument into s_str.got */
#define CALL_STR 110

/* What str_handler() copies to, 8 bytes, after a byte that must stay as it is */
static struct {
	char got[8];
	char after;
} s_str;

static int str_handler(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	if (nr != CALL_STR)
		return RTM_ENOSYS;
	memset(s_str.got, '#', sizeof(s_str.got));
	s_str.after = '!';
	return rtm_user_copy_str(s_str.got, (const char *)args[0], sizeof(s_str.got));
}

/*
 * The app thread's block. tail is its last 4 bytes, and no NUL: a string there ends in the
 * kernel's memory right after the block, where the thread may not read.
 */
struct str_block {
	char text[8];
	int32_t r[5];
	uint32_t done;
	char pad[RTM_DOMAIN_ALIGN - 4];
	char tail[4];
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

static struct {
	struct str_block b;
	char after[4];
} s_strw;

/* Not const: constants are in memory every thread may read */
static char s_kernel_str[8] = "kern";

static int copy_str(const char *s, char *got)
{
	int r = rtm_syscall(CALL_STR, (uintptr_t)s, 0, 0, 0);

	memcpy(got, s_str.got, sizeof(s_str.got));
	return r;
}

/* Runs as an app thread: hands the kernel strings */
static void user_str_entry(void *arg)
{
	struct str_block *b = arg;

	memcpy(b->tail, "wxyz", 4);
	memcpy(b->text, "hello", 6);
	b->r[0] = rtm_syscall(CALL_STR, (uintptr_t)b->text, 0, 0, 0);
	b->r[1] = rtm_syscall(CALL_STR, (uintptr_t)s_kernel_str, 0, 0, 0);
	b->r[2] = rtm_syscall(CALL_STR, (uintptr_t)b->tail, 0, 0, 0);
	/* Seven letters fit with their NUL, eight do not; the last call, for the runner to see */
	memcpy(b->text, "abcdefg", 8);
	b->r[3] = rtm_syscall(CALL_STR, (uintptr_t)b->text, 0, 0, 0);
	memcpy(b->text, "abcdefgh", 8);
	b->r[4] = rtm_syscall(CALL_STR, (uintptr_t)b->text, 0, 0, 0);
	b->done = 1;
}

void test_user_str(void)
{
	bool enforced = rtm_domain_enforced();
	char got[8];
	rtm_domain_t d;

	memset(&s_strw, 0, sizeof(s_strw));
	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;
	CHECK_EQ(rtm_domain_add(d, &s_strw.b, sizeof(s_strw.b), RTM_MEM_WRITE), RTM_OK);
	rtm_syscall_set_handler(str_handler);

	/* From a kernel thread: the string and its NUL; one too long is not copied at all */
	CHECK_EQ(copy_str("abc", got), RTM_OK);
	CHECK(memcmp(got, "abc\0####", 8) == 0);
	CHECK_EQ(copy_str("12345678", got), RTM_EINVAL);
	CHECK(memcmp(got, "########", 8) == 0);
	CHECK_EQ(s_str.after, '!');

	CHECK(rtm_thread_create(d, "user", user_str_entry, &s_strw.b, STACK_SIZE, HIGH_PRIO) !=
	      NULL);
	CHECK_EQ(s_strw.b.done, 1);
	CHECK_EQ(s_strw.b.r[0], RTM_OK);
	CHECK_EQ(s_strw.b.r[1], enforced ? RTM_EFAULT : RTM_OK);
	/* Its NUL is beyond the block: the thread may not read it */
	CHECK_EQ(s_strw.b.r[2], enforced ? RTM_EFAULT : RTM_OK);
	CHECK_EQ(s_strw.b.r[3], RTM_OK);
	CHECK_EQ(s_strw.b.r[4], RTM_EINVAL);
	CHECK(memcmp(s_str.got, "########", 8) == 0);
	CHECK_EQ(s_str.after, '!');

	osal_sleep_ms(1);
	CHECK_EQ(rtm_domain_delete(d), RTM_OK);
	rtm_syscall_set_handler(NULL);
}
