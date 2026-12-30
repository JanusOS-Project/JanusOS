// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Protection domains. With CONFIG_USERSPACE each is a Zephyr memory domain.
 */
#include "internal.h"

#include <string.h>

/* Serializes changes to every domain's blocks */
static K_MUTEX_DEFINE(s_domain_mutex);

bool rtm_domain_enforced(void)
{
	return IS_ENABLED(CONFIG_USERSPACE);
}

int rtm_domain_max_blocks(void)
{
#ifdef CONFIG_USERSPACE
	return MIN(arch_mem_domain_max_partitions_get(), RTM_DOMAIN_BLOCKS);
#else
	return RTM_DOMAIN_BLOCKS;
#endif
}

rtm_domain_t rtm_domain_create(void)
{
	struct rtm_domain *d;

	if (k_is_in_isr())
		return NULL;
	d = osal_malloc(sizeof(*d));
	if (d == NULL)
		return NULL;
	memset(d, 0, sizeof(*d));
#ifdef CONFIG_USERSPACE
	if (k_mem_domain_init(&d->dom, 0, NULL) != 0) {
		osal_free(d);
		return NULL;
	}
#endif
	return d;
}

#ifdef CONFIG_USERSPACE
static k_mem_partition_attr_t domain_attr(uint32_t flags)
{
	if (flags & RTM_MEM_WRITE)
		return K_MEM_PARTITION_P_RW_U_RW;
	if (flags & RTM_MEM_EXEC)
		return K_MEM_PARTITION_P_RX_U_RX;
	return K_MEM_PARTITION_P_RO_U_RO;
}
#endif

int rtm_domain_add(rtm_domain_t d, void *start, size_t size, uint32_t flags)
{
	uintptr_t s = (uintptr_t)start;
#ifdef CONFIG_USERSPACE
	struct k_mem_partition part;
#endif
	int ret = RTM_OK;

	if (d == NULL || k_is_in_isr() || size == 0 || s % RTM_DOMAIN_ALIGN != 0 ||
	    size % RTM_DOMAIN_ALIGN != 0 || s + (size - 1) < s ||
	    (flags & ~(RTM_MEM_WRITE | RTM_MEM_EXEC)) != 0 ||
	    flags == (RTM_MEM_WRITE | RTM_MEM_EXEC))
		return RTM_EINVAL;

	k_mutex_lock(&s_domain_mutex, K_FOREVER);
	for (int i = 0; i < d->nblocks; i++) {
		const struct rtm_domain_block *b = &d->blocks[i];

		/* Compared through the last bytes, so a block that ends memory cannot wrap */
		if (s <= b->start + (b->size - 1) && b->start <= s + (size - 1)) {
			ret = RTM_EINVAL;
			goto out;
		}
	}
	if (d->nblocks >= rtm_domain_max_blocks()) {
		ret = RTM_ENOMEM;
		goto out;
	}
#ifdef CONFIG_USERSPACE
	part.start = s;
	part.size = size;
	part.attr = domain_attr(flags);
	/* Zephyr copies the partition; it can only fail on what was checked above */
	if (k_mem_domain_add_partition(&d->dom, &part) != 0) {
		ret = RTM_ERROR;
		goto out;
	}
#endif
	d->blocks[d->nblocks].start = s;
	d->blocks[d->nblocks].size = size;
	d->nblocks++;
out:
	k_mutex_unlock(&s_domain_mutex);
	return ret;
}

/*
 * Its memory stays until its last thread is reclaimed, which may be after the domain is deleted:
 * see unreaped
 */
int rtm_domain_delete(rtm_domain_t d)
{
	k_spinlock_key_t key;
	bool busy, now;
#ifdef CONFIG_USERSPACE
	int ret;
#endif

	if (d == NULL || k_is_in_isr())
		return RTM_EINVAL;
	key = k_spin_lock(&rtm_lock);
	busy = d->threads > 0;
	k_spin_unlock(&rtm_lock, key);
	if (busy)
		return RTM_EINVAL;
#ifdef CONFIG_USERSPACE
	/* Only architectures with page tables keep anything of their own for a domain */
	ret = k_mem_domain_deinit(&d->dom);
	if (ret != 0 && ret != -ENOTSUP)
		return RTM_ERROR;
#endif
	key = k_spin_lock(&rtm_lock);
	d->deleted = true;
	now = d->unreaped == 0;
	k_spin_unlock(&rtm_lock, key);
	if (now)
		osal_free(d);
	return RTM_OK;
}
