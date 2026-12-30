// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's one place for a question, see question.h.
 */

#include "question.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

static struct k_spinlock s_lock;
static struct {
	enum question who;
	/* When it is over at the latest, while somebody has it; else when the next one may come */
	int64_t until;
} s_question;

bool question_take(enum question who, uint32_t ms)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	int64_t now = k_uptime_get();
	bool taken = s_question.who == QUESTION_NONE && now >= s_question.until;

	if (taken) {
		s_question.who = who;
		s_question.until = now + ms;
	}
	k_spin_unlock(&s_lock, key);
	return taken;
}

void question_end(enum question who)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	if (s_question.who == who) {
		s_question.who = QUESTION_NONE;
		s_question.until = k_uptime_get() + QUESTION_REST_MS;
	}
	k_spin_unlock(&s_lock, key);
}

bool question_open(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool open = s_question.who != QUESTION_NONE;

	k_spin_unlock(&s_lock, key);
	return open;
}

uint32_t question_wait(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	int64_t left = MAX(s_question.until - k_uptime_get(), 0);

	/* The end is the owner's to say, and the rest comes after it */
	if (s_question.who != QUESTION_NONE)
		left += QUESTION_REST_MS;
	k_spin_unlock(&s_lock, key);
	return (uint32_t)left;
}
