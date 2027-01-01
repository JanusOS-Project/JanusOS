// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A session of the Janus Companion Protocol between a phone and the watch: Hello and what holds
 * before and after it, messages, credit both ways, and every way it ends
 * (docs/architecture/companion-protocol.md, "Conformance").
 */
#include "harness.h"
#include "phone.h"

#include "datacenter/topics/phone.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"

#include <string.h>

enum {
	OK,
	UNKNOWN,
	INVALID,
	NOT_READY,
	BUSY
};
enum {
	DONE,
	PROTOCOL,
	SEQUENCE,
	TOO_LONG,
	VERSION,
	NO_HELLO,
	SECURITY,
	FORGOTTEN,
	RESTART,
	OVERLOAD
};

static const uint8_t s_long[CONFIG_JANUS_COMPANION_PACKET_MAX + 1] = { 0x20, 0, 0, 4 };

static struct dc_phone_link link_now(void)
{
	struct dc_phone_link l = { 0 };

	CHECK_EQ(dc_read(&dc_phone_link, &l, sizeof(l)), DC_OK);
	return l;
}

static int ping(uint8_t size)
{
	jcp_Ping request = { .data = { .size = size } }, response;
	int status;

	for (uint8_t i = 0; i < size; i++)
		request.data.bytes[i] = (uint8_t)(i + size);
	status = phone_call(0, 3, jcp_Ping_fields, &request, jcp_Ping_fields, &response);
	if (status == OK) {
		CHECK_EQ(response.data.size, size);
		CHECK(memcmp(response.data.bytes, request.data.bytes, size) == 0);
	}
	return status;
}

/* ---------------------------------------------------------------- Hello */

/* What the watch's start would have found, "" for nothing */
static void publish_jbm(const char *version)
{
	struct dc_system_boot_manager jbm = { 0 };

	snprintf(jbm.version, sizeof(jbm.version), "%s", version);
	CHECK_EQ(dc_publish(&dc_system_boot_manager, &jbm, sizeof(jbm)), DC_OK);
}

/* Say Hello and wait: how long its answer took, in ms */
static uint32_t time_hello(jcp_HelloResponse *r)
{
	jcp_HelloRequest request = phone_hello_request();
	const struct phone_message *m;
	uint32_t start;
	uint16_t id;

	phone_connect();
	start = osal_time_ms();
	id = phone_ask(0, 1, jcp_HelloRequest_fields, &request);
	m = phone_answer(id, 10000);
	CHECK(m != NULL && m->status == OK);
	if (m != NULL)
		CHECK(phone_decode(m, jcp_HelloResponse_fields, r));
	return osal_time_ms() - start;
}

static void look(bool on)
{
	const struct dc_phone_music_follow f = { .on = on };

	CHECK_EQ(test_command(&dc_phone_music_follow, &f, sizeof(f)), DC_OK);
}

static void check_media(uint8_t music, bool ready)
{
	struct dc_phone_features features = { 0 };
	struct dc_phone_music m = { .state = 77 };

	CHECK_EQ(dc_read(&dc_phone_music, &m, sizeof(m)), DC_OK);
	CHECK_EQ(m.state, music);
	CHECK_EQ(dc_read(&dc_phone_features, &features, sizeof(features)), DC_OK);
	CHECK_EQ(features.media == DC_FEATURE_READY, ready);
}

/* A Hello that is not answered yet, of a phone that plays while somebody looks: it is not asked
 * for anything, and what it says counts for nothing. Its number */
static uint16_t wait_with_media(void)
{
	static const jcp_MediaState plays = { .status = jcp_MEDIA_STATUS_TRACK, .playing = true };
	jcp_HelloRequest request;
	uint16_t hello;

	phone.has_media = true;
	request = phone_hello_request();
	phone_connect();
	hello = phone_ask(0, 1, jcp_HelloRequest_fields, &request);
	CHECK_EQ(phone_call(0x11, 1, jcp_MediaState_fields, &plays, NULL, NULL), NOT_READY);
	CHECK(phone_request(1000) == NULL);
	CHECK(phone_answer(hello, 0) == NULL);
	check_media(DC_MUSIC_NO_PHONE, false);
	return hello;
}

/* Hello has its answer: now the phone hears that somebody looks, and is heard */
static void go_on_with_media(void)
{
	static const jcp_MediaState plays = { .status = jcp_MEDIA_STATUS_TRACK, .playing = true };
	const struct phone_message *m = phone_request(100);

	CHECK(m != NULL && m->service == 0x11 && m->method == 3);
	check_media(DC_MUSIC_NO_PHONE, true);
	CHECK_EQ(phone_call(0x11, 1, jcp_MediaState_fields, &plays, NULL, NULL), OK);
	check_media(DC_MUSIC_TRACK, true);
}

/*
 * The watch reads which JBM is beside it some time after its start, and a phone may be faster. Its
 * Hello, the only one of a session, waits for that, but not for long
 */
void test_hello_boot_manager(void)
{
	jcp_HelloRequest request = phone_hello_request();
	jcp_HelloResponse r = jcp_HelloResponse_init_zero;
	const struct phone_message *m;
	uint32_t took;
	uint16_t hello;

	/* Nothing is read in time: the answer goes without it, and the session is like any other */
	took = time_hello(&r);
	CHECK(took >= 3000 && took < 3100);
	CHECK(!r.device.has_boot_manager);
	CHECK(strlen(r.device.model) > 0 && strlen(r.device.firmware) > 0);
	CHECK_EQ(ping(3), OK);
	phone_leave();

	/* Meanwhile it is as before Hello, and there is one. The phone may leave */
	phone_connect();
	hello = phone_ask(0, 1, jcp_HelloRequest_fields, &request);
	CHECK_EQ(ping(3), NOT_READY);
	CHECK_EQ(phone_call(0, 1, jcp_HelloRequest_fields, &request, NULL, NULL), INVALID);
	phone_listen(1000);
	CHECK(phone_answer(hello, 0) == NULL);
	phone_leave();

	/* A phone that plays, too: one that leaves meanwhile, and one that waits to the end */
	look(true);
	(void)wait_with_media();
	phone_leave();
	check_media(DC_MUSIC_NO_PHONE, false);
	hello = wait_with_media();
	m = phone_answer(hello, 3000);
	CHECK(m != NULL && m->status == OK);
	go_on_with_media();
	phone_leave();
	check_media(DC_MUSIC_NO_PHONE, false);

	/* It is read while the phone waits: the answer goes at once, with it */
	hello = wait_with_media();
	publish_jbm("0.0.2");
	m = phone_answer(hello, 100);
	CHECK(m != NULL && m->status == OK);
	if (m != NULL)
		CHECK(phone_decode(m, jcp_HelloResponse_fields, &r));
	CHECK(r.device.has_boot_manager);
	CHECK_STR(r.device.boot_manager, "0.0.2");
	go_on_with_media();
	/* Longer than the wait: nothing of it is left */
	phone_listen(5000);
	CHECK_EQ(ping(3), OK);
	phone_leave();
	look(false);
	phone_defaults();

	/* The watch has looked and does not know it: no wait, and no field */
	publish_jbm("");
	took = time_hello(&r);
	CHECK(took < 100);
	CHECK(!r.device.has_boot_manager);
	phone_leave();

	/* The longest there is */
	publish_jbm("255.255.65535-1a2b3c4d5e6+debug");
	took = time_hello(&r);
	CHECK(took < 100);
	CHECK(r.device.has_boot_manager);
	CHECK_STR(r.device.boot_manager, "255.255.65535-1a2b3c4d5e6+debug");
	phone_leave();

	/* From here on as on any watch, and without a phone, as at the start */
	publish_jbm("0.0.1-1a2b3c4+debug");
	link_set_known(false);
}

/* What each side learns, and what the watch shows of it: phone/link */
void test_hello(void)
{
	static const uint32_t served[] = { 1, 2, 3, 4, 0x11, 0x21 };
	jcp_HelloRequest request = phone_hello_request();
	struct dc_settings_device settings;
	struct dc_phone_link l;
	jcp_HelloResponse r;

	CHECK_EQ(link_now().state, DC_PHONE_NONE);
	link_set_known(true);
	CHECK_EQ(link_now().state, DC_PHONE_AWAY);
	CHECK_STR(link_now().name, "");

	phone_connect();
	osal_sleep_ms(1);
	CHECK_EQ(link_now().state, DC_PHONE_AWAY);
	snprintf(request.phone.name, sizeof(request.phone.name),
		 "Al\x01ice's \xe6\x89\x8b\xe6\x9c\xba");
	CHECK_EQ(phone_say_hello(&request, &r), OK);
	CHECK_EQ(r.major, 1);
	CHECK_EQ(r.minor, 0);
	CHECK_EQ(r.limits.max_message, CONFIG_JANUS_COMPANION_MESSAGE_MAX);
	CHECK_EQ(r.limits.window, CONFIG_JANUS_COMPANION_WINDOW);
	CHECK_EQ(r.limits.max_requests, CONFIG_JANUS_COMPANION_REQUESTS_MAX);
	CHECK(r.has_device && strlen(r.device.model) > 0 && strlen(r.device.firmware) > 0);
	CHECK_EQ(dc_read(&dc_settings_device, &settings, sizeof(settings)), DC_OK);
	CHECK_STR(r.device.name, settings.name);
	/* The board has no serial number */
	CHECK(!r.device.has_serial);
	CHECK(r.device.has_boot_manager);
	CHECK_STR(r.device.boot_manager, "0.0.1-1a2b3c4+debug");
	CHECK_EQ(r.services_count, DC_ARRAY_SIZE(served));
	for (unsigned int i = 0; i < r.services_count; i++) {
		CHECK_EQ(r.services[i].id, served[i]);
		/* The activity service with the heart rate's history, the others as they began */
		CHECK_EQ(r.services[i].version, served[i] == 3 ? 2 : 1);
		CHECK_EQ(r.services[i].features, i == 0 ? 1 : 0);
	}

	l = link_now();
	CHECK_EQ(l.state, DC_PHONE_CONNECTED);
	CHECK_EQ(l.platform, DC_PHONE_DESKTOP);
	/* A name to show, whatever the phone says */
	CHECK_STR(l.name, "Al ice's \xe6\x89\x8b\xe6\x9c\xba");

	/* The name stays known while the phone is away, and is forgotten with it */
	phone_leave();
	l = link_now();
	CHECK_EQ(l.state, DC_PHONE_AWAY);
	CHECK_STR(l.name, "Al ice's \xe6\x89\x8b\xe6\x9c\xba");
	link_set_known(false);
	CHECK_EQ(link_now().state, DC_PHONE_NONE);
	CHECK_STR(link_now().name, "");
	link_set_known(true);

	/* A phone of a kind this version does not know */
	phone.platform = (jcp_Platform)99;
	phone_hello();
	CHECK_EQ(link_now().platform, DC_PHONE_UNKNOWN);
	phone_leave();
}

/* Before Hello is answered nothing else is, and only messages of 1024 bytes are taken */
void test_hello_first(void)
{
	jcp_HelloRequest request = phone_hello_request();
	const struct phone_message *m;
	jcp_HelloResponse r;
	uint16_t hello, early;

	phone_connect();
	CHECK_EQ(ping(3), NOT_READY);
	CHECK_EQ(phone_call(1, 1, NULL, NULL, NULL, NULL), NOT_READY);
	CHECK_EQ(phone_call(77, 1, NULL, NULL, NULL, NULL), NOT_READY);
	CHECK_EQ(phone_say_hello(&request, &r), OK);
	CHECK_EQ(ping(3), OK);
	/* A second one changes nothing */
	request.limits.window = 1;
	CHECK_EQ(phone_call(0, 1, jcp_HelloRequest_fields, &request, NULL, NULL), INVALID);
	CHECK_EQ(ping(4), OK);
	phone_leave();

	/*
	 * Right behind Hello, before its answer is out: packets so short that it takes more than
	 * the first window
	 */
	phone.packet = 20;
	phone_connect();
	phone.credits = false;
	hello = phone_ask(0, 1, jcp_HelloRequest_fields, &request);
	early = phone_ask(0, 3, NULL, NULL);
	phone_listen(100);
	/* It stopped at 4 packets, beside credit for the 5 of the phone, and has answered nobody */
	CHECK_EQ(link_janus.sent, 4 + 2);
	CHECK(phone_answer(hello, 0) == NULL);
	phone.credits = true;
	phone_credit();
	m = phone_answer(hello, 1000);
	CHECK(m != NULL && m->status == OK);
	m = phone_answer(early, 1000);
	CHECK(m != NULL && m->status == NOT_READY);
	phone_leave();
}

void test_hello_bad(void)
{
	static const jcp_Limits bad[] = {
		{ .max_message = 1023, .window = 8, .max_requests = 4 },
		{ .max_message = 1024, .window = 0, .max_requests = 4 },
		{ .max_message = 1024, .window = 128, .max_requests = 4 },
		{ .max_message = 1024, .window = 8, .max_requests = 0 },
	};
	static const jcp_Limits least = { .max_message = 1024, .window = 1, .max_requests = 1 };
	jcp_HelloRequest request = phone_hello_request();
	jcp_HelloResponse r;

	phone_connect();
	for (size_t i = 0; i < DC_ARRAY_SIZE(bad); i++) {
		request.limits = bad[i];
		CHECK_EQ(phone_say_hello(&request, &r), INVALID);
	}
	request.has_limits = false;
	CHECK_EQ(phone_say_hello(&request, &r), INVALID);
	CHECK_EQ(phone_call(0, 1, NULL, NULL, NULL, NULL), INVALID);
	CHECK_EQ(link_now().state, DC_PHONE_AWAY);
	/* None of them was a Hello: a good one still may come, with the least that is good */
	request = phone_hello_request();
	request.limits = least;
	CHECK_EQ(phone_say_hello(&request, &r), OK);
	CHECK_EQ(ping(64), OK);
	phone_leave();

	/* The watch answers another major version with its own, and it is for the phone to go */
	phone.major = 2;
	request = phone_hello_request();
	request.minor = 7;
	phone_connect();
	CHECK_EQ(phone_say_hello(&request, &r), OK);
	CHECK_EQ(r.major, 1);
	CHECK(link_put(&link_janus, "\x80\x00\x04", 3));
	CHECK_EQ(phone_ended(100), -1);
}

/* 20 s without Hello, whatever else the phone says */
void test_hello_late(void)
{
	uint32_t start = osal_time_ms();

	phone_connect();
	CHECK_EQ(phone_ended(30000), NO_HELLO);
	CHECK(osal_time_ms() - start >= 20000 && osal_time_ms() - start < 20100);

	start = osal_time_ms();
	phone_connect();
	for (int i = 0; i < 3; i++) {
		phone_listen(6000);
		CHECK_EQ(ping(1), NOT_READY);
	}
	CHECK_EQ(phone_ended(30000), NO_HELLO);
	CHECK(osal_time_ms() - start >= 20000 && osal_time_ms() - start < 20100);

	/* Once it was there, a phone may stay as long as it likes without a word */
	phone_hello();
	phone_listen(3600 * 1000);
	CHECK_EQ(link_janus.sent, 1);
	CHECK_EQ(ping(1), OK);
	phone_leave();
}

/* ---------------------------------------------------------------- limits */

/* A Ping whose message is so long, with a field of a later version: whether the session goes on */
static bool long_ping(size_t length)
{
	static uint8_t payload[PHONE_MESSAGE_MAX];
	const struct vector_header h = { REQUEST, 0, 0, 3, 900 };
	/* What follows the field's number, 15, and its length, in two bytes */
	size_t rest = length - 8 - 3;
	const struct phone_message *m;

	payload[0] = 15 << 3 | 2;
	payload[1] = (uint8_t)(rest & 0x7f) | 0x80;
	payload[2] = (uint8_t)(rest >> 7);
	memset(payload + 3, 0x55, rest);
	phone_send(0, &h, payload, length - 8);
	m = phone_answer(900, 1000);
	return m != NULL && (m->status == OK || m->status == NOT_READY);
}

void test_limits(void)
{
	/* Before Hello */
	phone_connect();
	CHECK(long_ping(1024));
	CHECK(!long_ping(1025));
	CHECK_EQ(phone_ended(100), TOO_LONG);
	/* After it */
	phone_hello();
	CHECK(long_ping(1025));
	CHECK(long_ping(CONFIG_JANUS_COMPANION_MESSAGE_MAX));
	CHECK(!long_ping(CONFIG_JANUS_COMPANION_MESSAGE_MAX + 1));
	CHECK_EQ(phone_ended(100), TOO_LONG);
	/* And the next session begins with the first limits again */
	phone_connect();
	CHECK(!long_ping(1025));
	CHECK_EQ(phone_ended(100), TOO_LONG);

	/* Packets as long as the connection has them, from one to the next */
	phone.packet = 23 - 3;
	phone_hello();
	CHECK_EQ(link_janus.longest, 20);
	phone_leave();
}

void test_packet_grows(void)
{
	uint16_t id;

	phone.packet = 20;
	phone_hello();
	id = phone_ask(0, 3, jcp_Ping_fields, &(jcp_Ping){ .data = { .size = 64 } });
	CHECK(phone_answer(id, 100) != NULL);
	CHECK_EQ(link_janus.longest, 20);
	link_resize(&link_janus, 100);
	id = phone_ask(0, 3, jcp_Ping_fields, &(jcp_Ping){ .data = { .size = 64 } });
	CHECK(phone_answer(id, 100) != NULL);
	CHECK_EQ(link_janus.longest, 2 + 4 + 8 + 2 + 64);
	phone_leave();
	/* A link whose packets are too short for the protocol gets no session */
	phone.packet = 19;
	phone_connect();
	CHECK_EQ(phone_ended(100), -1);
}

/* ---------------------------------------------------------------- messages */

static void send_header(uint8_t kind, uint8_t status, uint16_t service, uint16_t method,
			uint16_t id)
{
	const struct vector_header h = { kind, status, service, method, id };

	phone_send(0, &h, NULL, 0);
}

void test_messages_unknown(void)
{
	const struct phone_message *m;

	phone_hello();
	CHECK_EQ(phone_call(0, 5, NULL, NULL, NULL, NULL), UNKNOWN);
	CHECK_EQ(phone_call(1, 0, NULL, NULL, NULL, NULL), UNKNOWN);
	CHECK_EQ(phone_call(1, 0x8001, NULL, NULL, NULL, NULL), UNKNOWN);
	/* The phone's own service, and one that is not there yet */
	CHECK_EQ(phone_call(5, 1, NULL, NULL, NULL, NULL), UNKNOWN);
	CHECK_EQ(phone_call(0x10, 1, NULL, NULL, NULL, NULL), UNKNOWN);

	/* Nobody answers these, nor does the session end */
	send_header(3, 0, 1, 1, 7);
	send_header(255, 0, 1, 1, 7);
	send_header(EVENT, 0, 1, 0x8001, 0);
	send_header(EVENT, 0, 99, 0x8001, 0);
	send_header(RESPONSE, 0, 5, 1, 7);
	send_header(RESPONSE, 200, 5, 1, 0);
	phone_listen(100);
	CHECK(phone_answer(7, 0) == NULL);

	/* The number is the asking side's: any but 0 */
	send_header(REQUEST, 0, 0, 3, 0);
	m = phone_answer(0, 1000);
	CHECK(m != NULL && m->status == INVALID);
	send_header(REQUEST, 99, 0, 3, 65535);
	m = phone_answer(65535, 1000);
	CHECK(m != NULL && m->status == OK);

	/* What does not decode */
	{
		static const uint8_t cut[] = { 0x08, 0x80 };
		const struct vector_header h = { REQUEST, 0, 0, 3, 800 };
		const struct vector_header empty = { REQUEST, 0, 1, 1, 801 };

		phone_send(0, &h, cut, sizeof(cut));
		m = phone_answer(800, 1000);
		CHECK(m != NULL && m->status == INVALID && m->len == 0);
		/* A method without a payload, too */
		phone_send(0, &empty, cut, sizeof(cut));
		m = phone_answer(801, 1000);
		CHECK(m != NULL && m->status == INVALID);
		/* But one that a later version has put something into is as good as empty */
		phone_send(0, &(struct vector_header){ REQUEST, 0, 1, 1, 802 }, "\x08\x01", 2);
		m = phone_answer(802, 1000);
		CHECK(m != NULL && m->status == OK);
	}
	CHECK_EQ(ping(2), OK);

	/* Shorter than a header: there is no answering that */
	CHECK(link_put(&link_janus, (uint8_t[]){ 0x30, phone_packets.tx_next, 1, 0, 0, 0, 0 }, 7));
	CHECK_EQ(phone_ended(100), PROTOCOL);
}

/* A phone that takes no answers: four wait, more are turned down, and at some point it is over */
void test_messages_many(void)
{
	const struct phone_message *m;
	uint16_t ids[20], twice;

	phone.window = 1;
	phone_hello();
	phone.credits = false;
	/* One goes out, and is all of the window */
	(void)phone_ask(0, 3, NULL, NULL);
	for (int i = 0; i < 6; i++)
		ids[i] = phone_ask(0, 3, NULL, NULL);
	phone_listen(50);
	/* Hello's answer, that one's, and credit for 8 packets of the phone */
	CHECK_EQ(link_janus.sent, 1 + 1 + 2);
	/* The number of one that waits */
	twice = ids[1];
	send_header(REQUEST, 0, 0, 3, twice);
	phone.credits = true;
	phone_credit();
	/* Each its answer: the first four, and two were too many */
	for (int i = 0; i < 6; i++) {
		m = phone_answer(ids[i], 1000);
		CHECK(m != NULL);
		if (m != NULL && i != 1)
			CHECK_EQ(m->status, i < 4 ? OK : BUSY);
	}
	/* And that one twice, INVALID for the second time */
	m = phone_answer(twice, 1000);
	CHECK(m != NULL);
	CHECK_EQ(ping(5), OK);

	phone.credits = false;
	(void)phone_ask(0, 3, NULL, NULL);
	for (int i = 0; i < 4 + 8; i++)
		(void)phone_ask(0, 3, NULL, NULL);
	phone_listen(50);
	CHECK(link_is_open(&link_janus));
	(void)phone_ask(0, 3, NULL, NULL);
	CHECK_EQ(phone_ended(100), OVERLOAD);
}

/* An answer that takes time holds up no other, and channel 0 passes channel 1 */
void test_messages_order(void)
{
	const struct vector_header on_1 = { REQUEST, 0, 4, 1, 700 };
	const struct phone_message *m;
	uint32_t slow_ms, fast_ms;
	uint16_t slow, fast;
	jcp_SetTimeRequest t = { .unix_ms = 1799143200100ull };

	phone_hello();
	slow = phone_ask(2, 1, jcp_SetTimeRequest_fields, &t);
	fast = phone_ask(0, 3, NULL, NULL);
	m = phone_answer(fast, 100);
	CHECK(m != NULL);
	fast_ms = m != NULL ? m->at_ms : 0;
	m = phone_answer(slow, 3000);
	CHECK(m != NULL && m->status == OK);
	slow_ms = m != NULL ? m->at_ms : 0;
	CHECK(slow_ms > fast_ms);
	phone_leave();

	/* An answer comes on the channel of its request, in pieces between which others go */
	phone.packet = 20;
	phone.window = 2;
	phone_hello();
	phone.credits = false;
	phone_send(1, &on_1, NULL, 0);
	osal_sleep_ms(5);
	fast = phone_ask(0, 3, NULL, NULL);
	osal_sleep_ms(5);
	phone.credits = true;
	/* Two pieces of the long one are out already, and there are more */
	m = phone_answer(fast, 1000);
	CHECK(m != NULL && m->channel == 0);
	fast_ms = m != NULL ? m->order : 0;
	m = phone_answer(700, 1000);
	CHECK(m != NULL && m->channel == 1 && m->status == OK && m->len > 30);
	CHECK(m != NULL && m->order > fast_ms);
	phone_leave();
}

/* ---------------------------------------------------------------- the end */

static void check_works(void)
{
	phone_defaults();
	phone_hello();
	CHECK_EQ(ping(9), OK);
	phone_leave();
}

/* The watch goes: the phone is told why at once, whatever else is under way */
void test_end_by_watch(void)
{
	uint32_t start;

	phone_hello();
	start = osal_time_ms();
	CHECK(link_leave(&link_janus, LINK_STOPPING));
	CHECK(osal_time_ms() - start < 20);
	CHECK_EQ(phone_ended(100), RESTART);
	/* It need not have been a restart */
	check_works();
	/* Before Hello as well; and with requests of the phone that are not taken yet */
	phone_connect();
	CHECK(link_leave(&link_janus, LINK_FORGOTTEN));
	CHECK_EQ(phone_ended(100), FORGOTTEN);
	phone_hello();
	for (int i = 0; i < 5; i++)
		(void)phone_ask(4, 1, NULL, NULL);
	CHECK(link_leave(&link_janus, LINK_STOPPING));
	CHECK_EQ(phone_ended(100), RESTART);
	/* A phone that takes nothing gets its reason all the same: that needs no credit */
	phone.window = 1;
	phone_hello();
	phone.credits = false;
	for (int i = 0; i < 4; i++)
		(void)phone_ask(4, 1, NULL, NULL);
	CHECK(link_leave(&link_janus, LINK_STOPPING));
	CHECK_EQ(phone_ended(100), RESTART);
	check_works();
}

/* The phone closes: the watch says nothing back, and ends the connection */
void test_end_by_phone(void)
{
	uint32_t sent;

	phone_hello();
	phone_listen(10);
	sent = link_janus.sent;
	CHECK(link_put(&link_janus, "\x80\x00\x00", 3));
	CHECK_EQ(phone_ended(1000), -1);
	CHECK_EQ(link_janus.sent, sent);
	CHECK_EQ(link_now().state, DC_PHONE_AWAY);
	check_works();
}

/* Gone after each packet of a conversation that leaves something under way in every feature */
void test_end_anywhere(void)
{
	static const jcp_SetTimeRequest t = { .unix_ms = 1799143200500ull };
	jcp_Settings settings = jcp_Settings_init_zero;
	jcp_SubscribeRequest subscribe = jcp_SubscribeRequest_init_zero;

	settings.has_goals = true;
	settings.goals.has_steps = true;
	subscribe.subscriptions_count = 3;
	subscribe.subscriptions[0].service = 1;
	subscribe.subscriptions[1].service = 3;
	subscribe.subscriptions[2].service = 4;
	for (int size = 0; size < 2; size++) {
		bool all = false;
		int cut = 0;

		phone.packet = size == 0 ? 20 : LINK_PACKET_MAX;
		while (!all && ++cut < 200) {
			const jcp_HelloRequest hello = phone_hello_request();

			link_janus.cut_after = cut;
			phone_connect();
			(void)phone_ask(0, 1, jcp_HelloRequest_fields, &hello);
			phone_listen(2);
			phone_packets.tx_window = CONFIG_JANUS_COMPANION_WINDOW;
			if (link_is_open(&link_janus)) {
				(void)phone_ask(0, 2, jcp_SubscribeRequest_fields, &subscribe);
				(void)phone_ask(2, 1, jcp_SetTimeRequest_fields, &t);
				settings.goals.steps = 1000 + (uint32_t)cut;
				(void)phone_ask(4, 2, jcp_Settings_fields, &settings);
				(void)phone_ask(3, 2, NULL, NULL);
				(void)phone_ask(4, 1, NULL, NULL);
				phone_listen(3);
			}
			all = link_janus.cut_after > 0;
			link_janus.cut_after = 0;
			if (all)
				phone_leave();
			/*
			 * The next one comes while the last one's time is still being set, or not
			 */
			osal_sleep_ms(cut % 3 ? 5 : 1100);
		}
		/* The conversation was cut at every packet of it, of either side */
		CHECK(all && cut > (size == 0 ? 40 : 12));
	}
	osal_sleep_ms(1100);
	check_works();
}

/* More than the watch has room for while it is at something else: the link has to end it */
void test_end_flood(void)
{
	static const uint8_t credit[] = { 0x40, 0xff, 4 };
	uint8_t packet[LINK_PACKET_MAX] = { 0x20, 0, 0, 4 };
	int taken = 0;

	/* All at once, before the watch's thread gets to run: this one is above it */
	phone_connect();
	while (taken < 1000 && link_put(&link_janus, packet, sizeof(packet))) {
		packet[0] = 0;
		packet[1]++;
		taken++;
	}
	/* It has room for the window it announces, at the longest packets */
	CHECK(taken >= CONFIG_JANUS_COMPANION_WINDOW && taken < 20);
	CHECK(!link_is_open(&link_janus));
	CHECK_EQ(phone_ended(100), -1);
	/* And for credit besides */
	phone_connect();
	for (taken = 0; taken < 60; taken++)
		CHECK(link_put(&link_janus, credit, sizeof(credit)));
	osal_sleep_ms(10);
	CHECK(link_is_open(&link_janus));
	phone_leave();
	/* A longer packet than any is no better */
	phone_connect();
	CHECK(!link_put(&link_janus, s_long, CONFIG_JANUS_COMPANION_PACKET_MAX + 1));
	check_works();
}

/* A peer that comes before the last one's end is dealt with, and one that comes and goes at once */
void test_end_quick(void)
{
	for (int i = 0; i < 20; i++) {
		phone_connect();
		link_drop(&link_janus);
	}
	phone_connect();
	link_drop(&link_janus);
	phone_hello();
	CHECK_EQ(link_now().state, DC_PHONE_CONNECTED);
	link_drop(&link_janus);
	phone_hello();
	CHECK_EQ(link_now().state, DC_PHONE_CONNECTED);
	phone_leave();
	CHECK_EQ(link_now().state, DC_PHONE_AWAY);
}
