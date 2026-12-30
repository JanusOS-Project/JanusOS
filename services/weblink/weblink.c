// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JanusOS on the web page's link, JBM's own (link, dfu): the page asks what the watch is, told
 * JanusOS answers, and restarts it, into JanusOS again or into the JBM's menu, through the
 * command system/reboot (system/reboot.c). A package is refused as the receiver opens it:
 * JanusOS is installed and updated by JBM, which the page restarts the watch into first.
 *
 * Bluetooth comes up on a thread of its own, which then waits for a restart: asked a moment
 * after the answer is given, so that the answer is out on the link first, and off the system
 * work queue, where the reboot's handler runs. The link is ended before (link_stop()): the page
 * then finds JBM, or JanusOS again, as soon as it is up.
 *
 * Which JBM is beside this JanusOS is known only once the UI is up (system/boot_manager), later
 * than the link. The page's answer does not wait for it: it goes out without, and the page, which
 * asks again once it is trusted, hears it from then on.
 *
 * With CONFIG_JANUS_COMPANION it ends before any other restart too, on the same thread, which the
 * system work queue waits for (weblink_stopping()): a phone is to hear why the watch goes.
 */
#include "core/svc.h"
#ifdef CONFIG_JANUS_COMPANION
#include "phone/phone.h"
#endif

#include "janus_version.h"
#include "services/resources.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/power.h"
#include "dfu/dfu.h"
#include "link/link.h"
#include "osal/log.h"
#include "osal/osal.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

LOG_MODULE_DECLARE(weblink, CONFIG_JANUS_WEBLINK_LOG_LEVEL);

/* Time for the answer to go out before the board resets */
#define REBOOT_DELAY_MS 300
/* The thread that brings Bluetooth up, below the UI's */
#define START_STACK_SIZE 4096
#define START_PRIO	 20

/* Only development images advertise the resource editor. */
static const struct dfu_device_info s_info = {
	.model = CONFIG_JANUS_MODEL,
	.version = "JanusOS " JANUS_VERSION_FULL,
	.program = DFU_INFO_JANUS,
#ifdef CONFIG_JANUS_RESOURCE_EDITOR
	.flags = DFU_INFO_RESOURCES,
#endif
};
/* The same with the JBM beside it, told in its place once that is known */
static struct dfu_device_info s_info_jbm;
_Static_assert(sizeof(((struct dc_system_boot_manager *)0)->version) <= DFU_INFO_VERSION_FULL,
	       "DEVICE_INFO holds JBM's version");

/* Where the page asked to restart into, set before s_go is posted */
static volatile bool s_recovery;
static osal_sem_t s_go;
#ifdef CONFIG_JANUS_COMPANION
/* The link is up; it has ended, which s_ended is posted for; and it has to, without the page */
static volatile bool s_up, s_over, s_leave;
static osal_sem_t s_ended;
#endif

static int on_reboot(uint8_t into, void *user)
{
	(void)user;
	s_recovery = into == DFU_REBOOT_JBM;
	link_stopping();
	osal_sem_post(s_go);
	return DFU_ERR_NONE;
}

static const struct dfu_control s_control = {
	.reboot = on_reboot,
#ifdef CONFIG_JANUS_RESOURCE_EDITOR
	.resource = resource_request,
#endif
};

/* No package: refused as soon as its control packet checks out, nothing else is called */
static int sink_prepare(const struct dfu_image *imgs, size_t n, void *user)
{
	(void)imgs;
	(void)n;
	(void)user;
	LOG_WRN("a package refused: JanusOS takes none");
	return DFU_ERR_NOT_READY;
}

static int sink_begin(uint8_t img_id, uint32_t size, void *user)
{
	(void)img_id;
	(void)size;
	(void)user;
	return -ENOTSUP;
}

static int sink_write(uint8_t img_id, uint32_t off, const void *buf, size_t len, void *user)
{
	(void)img_id;
	(void)off;
	(void)buf;
	(void)len;
	(void)user;
	return -ENOTSUP;
}

static int sink_read(uint8_t img_id, uint32_t off, void *buf, size_t len, void *user)
{
	(void)img_id;
	(void)off;
	(void)buf;
	(void)len;
	(void)user;
	return -ENOTSUP;
}

static void sink_end(int status, void *user)
{
	(void)status;
	(void)user;
}

static const struct dfu_sink s_sink = {
	.prepare = sink_prepare,
	.begin = sink_begin,
	.write = sink_write,
	.read = sink_read,
	.end = sink_end,
};

#ifdef CONFIG_JANUS_WEBLINK_IDLE_ADV
static void on_screen(const struct dc_topic *topic, const void *data, void *user)
{
	struct dc_system_screen screen;
	struct dc_power_profile profile;
	bool saving;

	(void)topic;
	(void)user;
	(void)data;
	saving = dc_read(&dc_power_profile, &profile, sizeof(profile)) == DC_OK &&
		 profile.slow_advertising;
	if (dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK)
		link_idle_advertising(screen.state != DC_SCREEN_ON, saving);
}
#endif

/* Published once per start. The one told is not to change: a second time is passed over */
static void on_boot_manager(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_system_boot_manager *jbm = data;

	(void)topic;
	(void)user;
	if (jbm->version[0] == '\0' || s_info_jbm.boot_manager[0] != '\0')
		return;
	s_info_jbm = s_info;
	memcpy(s_info_jbm.boot_manager, jbm->version, sizeof(jbm->version));
	dfu_set_device_info(&s_info_jbm);
}

/*
 * The menu not to be had: the link is down by now, so the watch restarts all the same, for the page
 * to find it again
 */
static void on_answer(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	if (status == DC_OK || !s_recovery)
		return;
	s_recovery = false;
	osal_sem_post(s_go);
}

/* End the link. Once is enough with a companion: a restart that follows would have it again */
static void stop(void)
{
#ifdef CONFIG_JANUS_COMPANION
	if (s_over)
		return;
#endif
	link_stop(LINK_NEXT_OURS);
#ifdef CONFIG_JANUS_COMPANION
	s_over = true;
	osal_sem_post(s_ended);
#endif
}

#ifdef CONFIG_JANUS_COMPANION
/*
 * link_stop() may take longer, with a host that is slow to agree on something or a flash that
 * holds the link's thread up, and is left to it then: the companion's last words come first in it
 */
void weblink_stopping(uint32_t wait_ms)
{
	if (!s_up || s_over)
		return;
	s_leave = true;
	osal_sem_post(s_go);
	if (osal_sem_wait(s_ended, wait_ms) != OSAL_OK)
		LOG_WRN("the link has not ended after %u ms", (unsigned int)wait_ms);
}
#endif

/* Bluetooth startup can wait on the controller for a second or two. */
static void run(void *arg)
{
	int rc;

	(void)arg;
	dfu_control_set(&s_control);
#ifdef CONFIG_JANUS_COMPANION
	phone_wait_storage();
#endif
	rc = link_start(&s_sink);
	if (rc != 0) {
		LOG_INF("not started (%d)", rc);
		return;
	}
#ifdef CONFIG_JANUS_COMPANION
	s_up = true;
#endif
	for (;;) {
		struct dc_system_reboot a;

		osal_sem_wait(s_go, OSAL_WAIT_FOREVER);
#ifdef CONFIG_JANUS_COMPANION
		if (s_leave) {
			stop();
			continue;
		}
#endif
		osal_sleep_ms(REBOOT_DELAY_MS);
		a.recovery = s_recovery;
		LOG_INF("restarting%s, as the web page asked",
			a.recovery ? " into JBM's menu" : "");
		stop();
		rc = dc_call(&dc_system_reboot, &a, sizeof(a), svc_system_ex(), on_answer, NULL,
			     DC_NO_TIMEOUT, NULL);
		if (rc != DC_OK)
			LOG_ERR("cannot restart (%d)", rc);
	}
}

int weblink_start(void)
{
	/* Before the link starts, and before the one that takes its place can come */
	dfu_set_device_info(&s_info);
	if (!dc_subscribe(&dc_system_boot_manager, svc_system_ex(), on_boot_manager, NULL))
		LOG_WRN("the page is not told which JBM there is");
#ifdef CONFIG_JANUS_WEBLINK_IDLE_ADV
	if (!dc_subscribe(&dc_power_profile, svc_system_ex(), on_screen, NULL))
		LOG_WRN("power profile subscription failed");
	if (!dc_subscribe(&dc_system_screen, svc_system_ex(), on_screen, NULL))
		LOG_WRN("screen subscription failed, keeping fast advertising");
#endif
	s_go = osal_sem_create(0, 1);
#ifdef CONFIG_JANUS_COMPANION
	s_ended = osal_sem_create(0, 1);
	if (s_ended == NULL)
		return -1;
#endif
	if (s_go == NULL ||
	    osal_thread_create("weblink", run, NULL, START_STACK_SIZE, START_PRIO) == NULL) {
		LOG_ERR("cannot start");
		return -1;
	}
	return 0;
}
