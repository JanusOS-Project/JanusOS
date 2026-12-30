// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A Bluetooth controller on QEMU that a program of the host is (janus,sim-hci): H4 packets through
 * two files in the directory QEMU runs in, by semihosting. The mps2 bridge has them there
 * (ports/mps2/bridge/bridge.c, --hci), and tools/companion/phone.py is such a program.
 *
 *   hci.in    what is for the board: the program appends to it, the board reads on. There is no
 *             interrupt, so its length is looked at each millisecond. What is in it when the host
 *             stack opens the controller was for another start, and is skipped
 *   hci.out   what the board sends, a FIFO the program reads. A byte 0 ahead of a packet says that
 *             the board has taken a data packet out of hci.in, which is how the program knows that
 *             its radio may send another: a controller has buffers for a few only, and a phone
 *             waits for them
 *
 * Data packets are taken at the pace of a radio (CONFIG_BLUETOOTH_SIM_HCI_ACL_PER_MS).
 */
#define DT_DRV_COMPAT janus_sim_hci

#include <zephyr/arch/common/semihost.h>
#include <zephyr/bluetooth/buf.h>
#include <zephyr/bluetooth/hci_types.h>
#include <zephyr/device.h>
#include <zephyr/drivers/bluetooth.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

LOG_MODULE_REGISTER(sim_hci, CONFIG_BLUETOOTH_SIM_HCI_LOG_LEVEL);

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <= 1, "one janus,sim-hci, two files");

#define POLL	   K_MSEC(1)
#define STACK_SIZE 2048
/* A few packets of the longest */
#define WAITING_MAX 2048
BUILD_ASSERT(WAITING_MAX >= 2 * BT_BUF_RX_SIZE);

struct sim_hci_data {
	/* bt_hci_driver_data must be first */
	struct bt_hci_driver_data common;
	long in, out;
	/* How far hci.in is read, and what of it is not a whole packet given to the host yet */
	long at;
	uint8_t waiting[WAITING_MAX];
	size_t len;
	struct k_timer poll;
	struct k_thread thread;
	bool running;
};

static K_KERNEL_STACK_DEFINE(s_stack, STACK_SIZE);

/* The first of the packets that wait, its length with the type's byte; 0 if it is not whole */
static size_t whole(const uint8_t *p, size_t len)
{
	size_t n;

	if (len >= 1 + sizeof(struct bt_hci_evt_hdr) && p[0] == BT_HCI_H4_EVT)
		n = 1 + sizeof(struct bt_hci_evt_hdr) + p[2];
	else if (len >= 1 + sizeof(struct bt_hci_acl_hdr) && p[0] == BT_HCI_H4_ACL)
		n = 1 + sizeof(struct bt_hci_acl_hdr) + sys_get_le16(&p[3]);
	else
		return 0;
	return n <= len ? n : 0;
}

/* A whole packet to the host stack, which may wait for a buffer, as the watch's driver does */
static void give(const struct device *dev, const uint8_t *p, size_t len)
{
	struct sim_hci_data *data = dev->data;
	static const uint8_t taken;
	struct net_buf *buf;

	buf = p[0] == BT_HCI_H4_ACL ? bt_buf_get_rx(BT_BUF_ACL_IN, K_FOREVER) :
				      bt_buf_get_evt(p[1], false, K_FOREVER);
	/* The buffer has the type's byte already */
	if (len - 1 > net_buf_tailroom(buf)) {
		LOG_ERR("a packet of %zu bytes is too long", len);
		net_buf_unref(buf);
	} else {
		net_buf_add_mem(buf, p + 1, len - 1);
		bt_hci_recv(dev, buf);
	}
	if (p[0] == BT_HCI_H4_ACL)
		(void)semihost_write(data->out, &taken, sizeof(taken));
}

static void take(const struct device *dev)
{
	struct sim_hci_data *data = dev->data;
	long more = semihost_flen(data->in) - data->at;
	unsigned int acl = 0;
	size_t done = 0, n;

	more = MIN(more, (long)(sizeof(data->waiting) - data->len));
	if (more > 0) {
		more = semihost_read(data->in, &data->waiting[data->len], more);
		if (more > 0) {
			data->at += more;
			data->len += (size_t)more;
		}
	}
	while ((n = whole(&data->waiting[done], data->len - done)) > 0) {
		if (data->waiting[done] == BT_HCI_H4_ACL &&
		    acl++ == CONFIG_BLUETOOTH_SIM_HCI_ACL_PER_MS)
			break;
		give(dev, &data->waiting[done], n);
		done += n;
	}
	if (done > 0) {
		data->len -= done;
		memmove(data->waiting, &data->waiting[done], data->len);
	}
}

static void rx_thread(void *p1, void *p2, void *p3)
{
	const struct device *dev = p1;
	struct sim_hci_data *data = dev->data;

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	for (;;) {
		k_timer_status_sync(&data->poll);
		take(dev);
	}
}

static int sim_hci_open(const struct device *dev)
{
	struct sim_hci_data *data = dev->data;

	data->in = semihost_open("hci.in", SEMIHOST_OPEN_RB);
	data->out = semihost_open("hci.out", SEMIHOST_OPEN_WB);
	if (data->in < 0 || data->out < 0) {
		LOG_ERR("no controller: run it with the bridge's --hci DIRECTORY");
		return -ENODEV;
	}
	data->at = semihost_flen(data->in);
	if (data->at < 0 || semihost_seek(data->in, data->at) != 0)
		return -EIO;
	data->len = 0;
	k_timer_init(&data->poll, NULL, NULL);
	k_timer_start(&data->poll, POLL, POLL);
	k_thread_create(&data->thread, s_stack, K_KERNEL_STACK_SIZEOF(s_stack), rx_thread,
			(void *)dev, NULL, NULL, K_PRIO_COOP(CONFIG_BT_RX_PRIO), 0, K_NO_WAIT);
	k_thread_name_set(&data->thread, "bt_hci_sim");
	data->running = true;
	return 0;
}

static int sim_hci_close(const struct device *dev)
{
	struct sim_hci_data *data = dev->data;

	if (data->running) {
		k_thread_abort(&data->thread);
		k_timer_stop(&data->poll);
		data->running = false;
	}
	(void)semihost_close(data->in);
	(void)semihost_close(data->out);
	return 0;
}

static int sim_hci_send(const struct device *dev, struct net_buf *buf)
{
	struct sim_hci_data *data = dev->data;

	/* One write is one packet, whole, whichever thread is next */
	if (semihost_write(data->out, buf->data, buf->len) != 0)
		return -EIO;
	net_buf_unref(buf);
	return 0;
}

static DEVICE_API(bt_hci, sim_hci_api) = {
	.open = sim_hci_open,
	.close = sim_hci_close,
	.send = sim_hci_send,
};

static const struct bt_hci_driver_config s_config = BT_DT_HCI_DRIVER_CONFIG_INST_GET(0);
static struct sim_hci_data s_data;

DEVICE_DT_INST_DEFINE(0, NULL, NULL, &s_data, &s_config, POST_KERNEL, CONFIG_BT_HCI_INIT_PRIORITY,
		      &sim_hci_api);
