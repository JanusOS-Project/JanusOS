// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The phone itself: phone/link, made from the bonds the link has and from the sessions. Until the
 * link has read them there is no telling whether there is a phone: UNAVAILABLE and not NONE. What
 * it can do, phone/features, from what each session's phone has listed. And phone/find, which goes
 * to a session whose phone can ring.
 */
#include "feature/text.h"
#include "host/host.h"

#include "datacenter/topics/phone.h"
#include "osal/log.h"

#include <errno.h>
#include <stddef.h>
#include <string.h>

LOG_MODULE_DECLARE(companion, CONFIG_JANUS_COMPANION_LOG_LEVEL);

_Static_assert((int)COMPANION_PLATFORM_UNKNOWN == (int)DC_PHONE_UNKNOWN &&
		       (int)COMPANION_PLATFORM_ANDROID == (int)DC_PHONE_ANDROID &&
		       (int)COMPANION_PLATFORM_IOS == (int)DC_PHONE_IOS &&
		       (int)COMPANION_PLATFORM_DESKTOP == (int)DC_PHONE_DESKTOP,
	       "a platform is passed on by its number");

/*
 * Each feature's field in the topic, and the platforms no app will ever have it on: what the user
 * is told of a phone that does not list it, and no more. A platform nothing is known of has no bit
 */
static const struct {
	size_t field;
	unsigned int never;
} s_features[] = {
	/* A computer has no ringer */
	[COMPANION_FEATURE_RING] = { offsetof(struct dc_phone_features, ring),
				     1U << COMPANION_PLATFORM_DESKTOP },
	[COMPANION_FEATURE_MEDIA] = { offsetof(struct dc_phone_features, media), 0 },
};
_Static_assert(DC_ARRAY_SIZE(s_features) == COMPANION_FEATURES, "each feature has its field");

/* The longest time phone/find has the phone ring, in s */
#define RING_MAX_S 60
/* phone/find calls that may wait for the phone at a time */
#define FINDS_MAX 4

/* A free one is NULL */
static dc_call_t s_finds[FINDS_MAX];
/* The link has said whether it has a bond; and that */
static bool s_told, s_known;

/* The session whose phone has introduced itself and has these features, the first one of several */
static struct companion_session *introduced(unsigned int features)
{
	size_t count;
	struct companion_session *s = host_sessions(&count);

	for (size_t i = 0; i < count; i++) {
		if (s[i].live && !s[i].ending && s[i].introduced &&
		    (s[i].features & features) == features)
			return &s[i];
	}
	return NULL;
}

/* While a phone is connected: the best that one of them can say */
static enum dc_phone_feature feature_of_phones(enum companion_feature f)
{
	size_t count;
	const struct companion_session *s = host_sessions(&count);

	if (introduced(1U << f) != NULL)
		return DC_FEATURE_READY;
	for (size_t i = 0; i < count; i++) {
		if (s[i].live && !s[i].ending && s[i].introduced && s[i].proto->ask != NULL &&
		    (s_features[f].never & 1U << s[i].platform) == 0)
			return DC_FEATURE_MISSING;
	}
	return DC_FEATURE_NEVER;
}

static void publish_features(enum dc_phone_state state)
{
	static const uint8_t without[] = {
		[DC_PHONE_UNAVAILABLE] = DC_FEATURE_UNKNOWN,
		[DC_PHONE_NONE] = DC_FEATURE_UNPAIRED,
		[DC_PHONE_AWAY] = DC_FEATURE_AWAY,
	};
	struct dc_phone_features features = { 0 };

	for (int f = 0; f < COMPANION_FEATURES; f++) {
		uint8_t *field = (uint8_t *)&features + s_features[f].field;

		*field = state == DC_PHONE_CONNECTED ? feature_of_phones(f) : without[state];
		features.update |= *field == DC_FEATURE_MISSING;
	}
	dc_publish(&dc_phone_features, &features, sizeof(features));
}

void feature_phone_changed(void)
{
	/* The name and platform stay known after the session: they are of the phone */
	static struct dc_phone_link link;
	const struct companion_session *s = introduced(0);

	if (s != NULL) {
		link.state = DC_PHONE_CONNECTED;
		link.platform = s->platform;
		memset(link.name, 0, sizeof(link.name));
		text_clean(link.name, sizeof(link.name), s->name);
	} else if (s_known) {
		link.state = DC_PHONE_AWAY;
	} else {
		memset(&link, 0, sizeof(link));
		link.state = s_told ? DC_PHONE_NONE : DC_PHONE_UNAVAILABLE;
	}
	dc_publish(&dc_phone_link, &link, sizeof(link));
	publish_features(link.state);
}

void feature_phone_known(bool known)
{
	s_told = true;
	s_known = known;
	feature_phone_changed();
}

static void on_rang(const struct companion_answer *answer, void *user)
{
	dc_call_t *find = user, call = *find;

	*find = NULL;
	dc_reply(call, host_status(answer->rc), NULL);
}

static void on_find(dc_call_t call, const void *args, void *user)
{
	const struct dc_phone_find *find = args;
	const struct companion_request request = {
		.ask = COMPANION_RING,
		.ring = { .seconds = find->seconds },
	};
	struct companion_session *s = introduced(1U << COMPANION_FEATURE_RING);
	size_t i = 0;
	int rc;

	(void)user;
	if (find->seconds > RING_MAX_S) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	if (s == NULL) {
		dc_reply(call, DC_ENODATA, NULL);
		return;
	}
	while (i < FINDS_MAX && s_finds[i] != NULL)
		i++;
	if (i == FINDS_MAX) {
		dc_reply(call, DC_EBUSY, NULL);
		return;
	}
	s_finds[i] = call;
	rc = host_ask(s, &request, on_rang, &s_finds[i]);
	if (rc != 0) {
		s_finds[i] = NULL;
		dc_reply(call, host_status(rc), NULL);
	}
}

int feature_phone_start(void)
{
	if (dc_command_handle(&dc_phone_find, host_exec(), on_find, NULL) != DC_OK) {
		LOG_ERR("cannot handle %s", dc_phone_find.name);
		return -ENOMEM;
	}
	feature_phone_changed();
	return 0;
}
