// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The host with two protocols at once: our own, and the tests' lines.h on an endpoint of its own.
 * And what the host does for any protocol: an endpoint that fails to start, a session given up.
 */
#include "harness.h"
#include "lines.h"
#include "phone.h"

#include "companion/companion.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/power.h"
#include "janus/drivers/emul_eta4662.h"
#include "sim_vbat.h"

#include <errno.h>
#include <string.h>

static const char *hear(uint32_t timeout_ms)
{
	static uint8_t packet[LINK_PACKET_MAX + 1];
	size_t len = link_get(&link_lines, packet, timeout_ms);

	packet[len] = '\0';
	return (const char *)packet;
}

static void tell(const char *line)
{
	CHECK(link_put(&link_lines, line, strlen(line)));
}

static uint8_t ring_now(void)
{
	struct dc_phone_features f = { 0 };

	CHECK_EQ(dc_read(&dc_phone_features, &f, sizeof(f)), DC_OK);
	return f.ring;
}

static struct dc_phone_link link_now(void)
{
	struct dc_phone_link l = { 0 };

	CHECK_EQ(dc_read(&dc_phone_link, &l, sizeof(l)), DC_OK);
	return l;
}

/* A protocol whose endpoint does not start is not there, and takes nobody's place */
void test_lines_start(void)
{
	link_lines.start_rc = -EIO;
	CHECK_EQ(companion_start(&companion_lines, &link_lines.endpoint), -EIO);
	link_lines.start_rc = 0;
	CHECK_EQ(companion_start(&companion_lines, &link_lines.endpoint), 0);
	/* There is room for two */
	CHECK_EQ(companion_start(&companion_lines, &link_lines.endpoint), -ENOMEM);
}

void test_lines(void)
{
	struct dc_power_battery b;
	struct dc_phone_music music;
	char want[32];

	link_open(&link_lines, 64);
	CHECK_STR(hear(100), "hello\n");
	CHECK_EQ(link_now().state, DC_PHONE_AWAY);
	/* In pieces, and two in one */
	tell("ti");
	tell("me 1799143200500 0 Europe/London\nsteps");
	tell("\n");
	CHECK(strncmp(hear(100), "steps ", 6) == 0);
	CHECK(strstr(hear(2000), " known\n") != NULL);
	CHECK_EQ(link_now().state, DC_PHONE_CONNECTED);
	CHECK_STR(link_now().name, "Lines");
	/* The protocol cannot ask a phone, so no app for it will ever ring */
	CHECK_EQ(ring_now(), DC_FEATURE_NEVER);
	tell("time 1799143200500 60\n");
	CHECK(strstr(hear(2000), " offset\n") != NULL);
	tell("time 1 0\n");
	CHECK_STR(hear(100), "error\n");
	tell("nonsense\n");
	CHECK_STR(hear(100), "error\n");

	/* The battery's changes, as long as it wants them */
	CHECK_EQ(dc_read(&dc_power_battery, &b, sizeof(b)), DC_OK);
	snprintf(want, sizeof(want), "battery %u 1\n", b.percent);
	tell("battery on\n");
	CHECK_STR(hear(100), want);
	emul_eta4662_input(SIM_CHARGER, true, EMUL_ETA4662_CHARGING);
	CHECK(strstr(hear(3000), " 2\n") != NULL);
	tell("battery off\n");
	emul_eta4662_input(SIM_CHARGER, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(3000);
	CHECK_STR(hear(0), "");

	/* What it plays, though nobody can ask it for the next track */
	tell("play A tune\n");
	CHECK_STR(hear(100), "ok\n");
	CHECK_EQ(dc_read(&dc_phone_music, &music, sizeof(music)), DC_OK);
	CHECK_EQ(music.state, DC_MUSIC_TRACK);
	CHECK_STR(music.title, "A tune");
	CHECK_EQ(music.can_next, 0);

	/* Our own beside it: neither is in the other's way. One that can ring is found */
	phone.has_media = true;
	phone_hello();
	CHECK_EQ(ring_now(), DC_FEATURE_READY);
	/* The first one with a track has the page */
	{
		const jcp_MediaState nothing = { .status = jcp_MEDIA_STATUS_NOTHING };

		CHECK_EQ(phone_call(0x11, 1, jcp_MediaState_fields, &nothing, NULL, NULL), 4);
		CHECK_EQ(dc_read(&dc_phone_music, &music, sizeof(music)), DC_OK);
		CHECK_EQ(music.state, DC_MUSIC_TRACK);
	}
	{
		const struct dc_phone_find find = { .seconds = 1 };
		const struct phone_message *m;

		CHECK_EQ(dc_call(&dc_phone_find, &find, sizeof(find), NULL, NULL, NULL, 1000, NULL),
			 DC_OK);
		m = phone_request(100);
		CHECK(m != NULL && m->service == 5);
	}
	tell("steps\n");
	CHECK(strncmp(hear(100), "steps ", 6) == 0);
	phone_leave();
	CHECK_EQ(link_now().state, DC_PHONE_CONNECTED);
	CHECK_STR(link_now().name, "Lines");
	CHECK_EQ(ring_now(), DC_FEATURE_NEVER);

	/* A line without an end: the protocol gives the session up */
	for (int i = 0; i < 2 && link_is_open(&link_lines); i++)
		(void)link_put(&link_lines, "0123456789012345678901234567890123456789", 40);
	CHECK(link_wait_end(&link_lines, 100));
	osal_sleep_ms(10);
	CHECK_EQ(link_now().state, DC_PHONE_AWAY);
	CHECK_EQ(dc_read(&dc_phone_music, &music, sizeof(music)), DC_OK);
	CHECK_EQ(music.state, DC_MUSIC_NO_PHONE);

	/* Both are told that the watch goes */
	link_open(&link_lines, 64);
	CHECK_STR(hear(100), "hello\n");
	phone_hello();
	CHECK(link_leave(&link_lines, LINK_STOPPING));
	CHECK_STR(hear(100), "bye\n");
	CHECK(link_leave(&link_janus, LINK_STOPPING));
	CHECK_EQ(phone_ended(100), 8);
}
