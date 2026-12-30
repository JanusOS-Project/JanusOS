// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The SF32LB52's RTC backup registers as Zephyr retained memory (sifli,sf32lb-rtc-backup, the
 * SoC devicetree's node, which Zephyr has no driver of yet).
 * The registers take only 32-bit accesses, so a read or write of bytes goes a whole register at
 * a time, and a write is a read, modify and write of each register it touches, under a spin
 * lock: the bytes of a register may belong to different users of the area.
 */

#define DT_DRV_COMPAT sifli_sf32lb_rtc_backup

#include <zephyr/device.h>
#include <zephyr/drivers/retained_mem.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/sys_io.h>

struct rtc_backup_config {
	mem_addr_t base;
	size_t size;
};

struct rtc_backup_data {
	struct k_spinlock lock;
};

static ssize_t rtc_backup_size(const struct device *dev)
{
	const struct rtc_backup_config *config = dev->config;

	return config->size;
}

/* retained_mem_read() has checked the range is inside the area */
static int rtc_backup_read(const struct device *dev, off_t offset, uint8_t *buffer, size_t size)
{
	const struct rtc_backup_config *config = dev->config;
	struct rtc_backup_data *data = dev->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	for (size_t i = 0; i < size; i++) {
		off_t at = offset + i;
		uint32_t word = sys_read32(config->base + (at & ~3));

		buffer[i] = word >> ((at & 3) * 8);
	}

	k_spin_unlock(&data->lock, key);
	return 0;
}

static int rtc_backup_write(const struct device *dev, off_t offset, const uint8_t *buffer,
			    size_t size)
{
	const struct rtc_backup_config *config = dev->config;
	struct rtc_backup_data *data = dev->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	for (size_t i = 0; i < size; i++) {
		off_t at = offset + i;
		mem_addr_t reg = config->base + (at & ~3);
		unsigned int shift = (at & 3) * 8;
		uint32_t word = sys_read32(reg);

		word &= ~(0xffU << shift);
		word |= (uint32_t)buffer[i] << shift;
		sys_write32(word, reg);
	}

	k_spin_unlock(&data->lock, key);
	return 0;
}

static int rtc_backup_clear(const struct device *dev)
{
	const struct rtc_backup_config *config = dev->config;
	struct rtc_backup_data *data = dev->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	for (size_t at = 0; at < config->size; at += 4)
		sys_write32(0, config->base + at);

	k_spin_unlock(&data->lock, key);
	return 0;
}

static DEVICE_API(retained_mem, rtc_backup_api) = {
	.size = rtc_backup_size,
	.read = rtc_backup_read,
	.write = rtc_backup_write,
	.clear = rtc_backup_clear,
};

/*
 * Early, before the clocks, as nothing of the RTC's is needed; but after the RTC's driver where it
 * is built, the registers being its node's
 */
#ifdef CONFIG_RTC_SF32LB
#define RTC_BACKUP_LEVEL POST_KERNEL
BUILD_ASSERT(CONFIG_RETAINED_MEM_SF32LB_RTC_BACKUP_INIT_PRIORITY > CONFIG_RTC_INIT_PRIORITY,
	     "the RTC backup registers start after the RTC's driver");
#else
#define RTC_BACKUP_LEVEL PRE_KERNEL_1
#endif

#define RTC_BACKUP_DEFINE(n)                                                               \
	BUILD_ASSERT(DT_INST_REG_SIZE(n) > 0 && DT_INST_REG_SIZE(n) % 4 == 0,              \
		     "RTC backup registers are 32-bit");                                   \
	static const struct rtc_backup_config rtc_backup_config_##n = {                    \
		.base = DT_INST_REG_ADDR(n),                                               \
		.size = DT_INST_REG_SIZE(n),                                               \
	};                                                                                 \
	static struct rtc_backup_data rtc_backup_data_##n;                                 \
	DEVICE_DT_INST_DEFINE(n, NULL, NULL, &rtc_backup_data_##n, &rtc_backup_config_##n, \
			      RTC_BACKUP_LEVEL,                                            \
			      CONFIG_RETAINED_MEM_SF32LB_RTC_BACKUP_INIT_PRIORITY,         \
			      &rtc_backup_api);

DT_INST_FOREACH_STATUS_OKAY(RTC_BACKUP_DEFINE)
