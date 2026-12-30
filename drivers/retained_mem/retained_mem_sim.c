// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Retained memory on QEMU (janus,sim-retained): retained.bin in the directory QEMU runs in,
 * through semihosting, beside the fake NAND's flash.bin (../nand/nand_sim_semihost.c). The mps2
 * bridge has it there under that name (ports/mps2/bridge/bridge.c). A copy in RAM, loaded as the
 * board starts and written through to the file at each write, so that the file is the memory at
 * every moment, a reset or a power cut of the simulator included.
 */
#define DT_DRV_COMPAT janus_sim_retained

#include <zephyr/arch/common/semihost.h>
#include <zephyr/device.h>
#include <zephyr/drivers/retained_mem.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <= 1, "one janus,sim-retained, one file");

#define SIZE DT_INST_PROP(0, size)

static uint8_t s_mem[SIZE];
static struct k_spinlock s_lock;
static long s_fd = -1;

static int sim_retained_init(const struct device *dev)
{
	long len;

	ARG_UNUSED(dev);
	s_fd = semihost_open("retained.bin", SEMIHOST_OPEN_RB_PLUS);
	if (s_fd < 0)
		s_fd = semihost_open("retained.bin", SEMIHOST_OPEN_WB_PLUS);
	if (s_fd < 0)
		return -ENOENT;
	len = semihost_flen(s_fd);
	if (len < 0)
		return -EIO;
	/* What the file does not have stays 0 */
	len = MIN(len, (long)sizeof(s_mem));
	if (len > 0 && semihost_read(s_fd, s_mem, len) != len)
		return -EIO;
	return 0;
}

static ssize_t sim_retained_size(const struct device *dev)
{
	ARG_UNUSED(dev);
	return sizeof(s_mem);
}

/* retained_mem_read() has checked the range is inside the area, as for a write */
static int sim_retained_read(const struct device *dev, off_t off, uint8_t *buf, size_t len)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	ARG_UNUSED(dev);
	memcpy(buf, s_mem + off, len);
	k_spin_unlock(&s_lock, key);
	return 0;
}

static int sim_retained_write(const struct device *dev, off_t off, const uint8_t *buf, size_t len)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	int rc = 0;

	ARG_UNUSED(dev);
	memcpy(s_mem + off, buf, len);
	/* The whole of it: a file that was new or short has all its bytes from the first write */
	if (semihost_seek(s_fd, 0) != 0 || semihost_write(s_fd, s_mem, sizeof(s_mem)) != 0)
		rc = -EIO;
	k_spin_unlock(&s_lock, key);
	return rc;
}

static int sim_retained_clear(const struct device *dev)
{
	static const uint8_t zero[SIZE];

	return sim_retained_write(dev, 0, zero, sizeof(zero));
}

static DEVICE_API(retained_mem, sim_retained_api) = {
	.size = sim_retained_size,
	.read = sim_retained_read,
	.write = sim_retained_write,
	.clear = sim_retained_clear,
};

DEVICE_DT_INST_DEFINE(0, sim_retained_init, NULL, NULL, NULL, PRE_KERNEL_1,
		      CONFIG_RETAINED_MEM_SIM_INIT_PRIORITY, &sim_retained_api);
