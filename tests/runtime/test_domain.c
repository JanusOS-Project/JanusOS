// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Protection domains: the checks on blocks, the limit, and sharing memory between domains.
 */
#include "harness.h"

#include "runtime/isolation/domain.h"

/* Blocks for the domains: enough for the largest domain, plus one to overflow it */
#define BLOCKS 18
static uint8_t s_blocks[BLOCKS][RTM_DOMAIN_ALIGN] __attribute__((aligned(RTM_DOMAIN_ALIGN)));

void test_domain(void)
{
	uint8_t *b = s_blocks[0];
	rtm_domain_t d, other;
	int max;

	max = rtm_domain_max_blocks();
	CHECK(max >= 1 && max <= BLOCKS - 2);
	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;

	CHECK_EQ(rtm_domain_add(NULL, b, RTM_DOMAIN_ALIGN, 0), RTM_EINVAL);
	CHECK_EQ(rtm_domain_add(d, b + 4, RTM_DOMAIN_ALIGN, 0), RTM_EINVAL);
	CHECK_EQ(rtm_domain_add(d, b, RTM_DOMAIN_ALIGN + 4, 0), RTM_EINVAL);
	CHECK_EQ(rtm_domain_add(d, b, 0, 0), RTM_EINVAL);
	CHECK_EQ(rtm_domain_add(d, b, RTM_DOMAIN_ALIGN, RTM_MEM_WRITE | RTM_MEM_EXEC), RTM_EINVAL);
	CHECK_EQ(rtm_domain_add(d, b, RTM_DOMAIN_ALIGN, 1u << 7), RTM_EINVAL);
	CHECK_EQ(rtm_domain_add(d, (void *)(UINTPTR_MAX - RTM_DOMAIN_ALIGN + 1),
				2 * RTM_DOMAIN_ALIGN, 0),
		 RTM_EINVAL);

	/* Two units, then one overlapping its second unit */
	CHECK_EQ(rtm_domain_add(d, s_blocks[0], 2 * RTM_DOMAIN_ALIGN, RTM_MEM_WRITE), RTM_OK);
	CHECK_EQ(rtm_domain_add(d, s_blocks[1], 2 * RTM_DOMAIN_ALIGN, 0), RTM_EINVAL);
	/* Fill the domain up with one-unit blocks after those two units */
	for (int i = 1; i < max; i++)
		CHECK_EQ(rtm_domain_add(d, s_blocks[i + 1], RTM_DOMAIN_ALIGN, 0), RTM_OK);
	CHECK_EQ(rtm_domain_add(d, s_blocks[max + 1], RTM_DOMAIN_ALIGN, 0), RTM_ENOMEM);

	/* Another domain may share memory that is in the first */
	other = rtm_domain_create();
	CHECK(other != NULL);
	CHECK_EQ(rtm_domain_add(other, s_blocks[0], RTM_DOMAIN_ALIGN, RTM_MEM_EXEC), RTM_OK);

	CHECK_EQ(rtm_domain_delete(other), RTM_OK);
	CHECK_EQ(rtm_domain_delete(d), RTM_OK);
	CHECK_EQ(rtm_domain_delete(NULL), RTM_EINVAL);
}
