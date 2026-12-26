// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Deliver actions through the owning app topic or an explicit system callback.
 */
#include "gui/gui.h"
#include "loader/loader.h"
#include "loader/plan.h"
#include "loader/slider.h"
#include "runtime/abi.h"

#include <string.h>

/* A component that is an app's page */
struct app_events {
	struct app_events *next;
	char *component;
	const struct dc_topic *events;
};

/* What an action of an app's page publishes, freed with its widget */
struct sender {
	const struct dc_topic *events;
	struct rtm_event ev;
};

static struct app_events *s_apps;

static struct app_events *app_of(const char *component)
{
	for (struct app_events *a = s_apps; a != NULL; a = a->next) {
		if (component != NULL && strcmp(a->component, component) == 0)
			return a;
	}
	return NULL;
}

int loader_app_events(const char *component, const struct dc_topic *events)
{
	struct app_events *a = lv_malloc_zeroed(sizeof(*a));

	if (a == NULL)
		return -1;
	a->component = lv_strdup(component);
	if (a->component == NULL) {
		lv_free(a);
		return -1;
	}
	a->events = events;
	a->next = s_apps;
	s_apps = a;
	return 0;
}

void loader_app_events_drop(const char *component)
{
	struct app_events **pp = &s_apps;

	while (*pp != NULL) {
		struct app_events *a = *pp;

		if (strcmp(a->component, component) != 0) {
			pp = &a->next;
			continue;
		}
		*pp = a->next;
		lv_free(a->component);
		lv_free(a);
	}
}

/* On the gui thread, as LVGL sends the widget the event */
static void send(lv_event_t *e)
{
	struct sender *s = lv_event_get_user_data(e);

#if CONFIG_JANUS_APP_EVENT_DATA_MAX >= 6
	if (s->ev.code == RTM_EVENT_VALUE_CHANGED) {
		lv_obj_t *obj = lv_event_get_current_target(e);
		int32_t value = 0;

		/* A Switch tells its state, a Slider its value and a Picker its: an option's index,
		 * or the number a range Picker's option stands for (plan_picker_value) */
		if (lv_obj_check_type(obj, &lv_switch_class))
			value = lv_obj_has_state(obj, LV_STATE_CHECKED);
		else if (!slider_value(obj, &value))
			plan_picker_value(obj, &value);
		lv_snprintf(s->ev.user_data, sizeof(s->ev.user_data), "%d", value);
	}
#endif
	dc_publish(s->events, &s->ev, sizeof(s->ev));
}

/* The name and function have static lifetime. Registration runs once,
 * on the GUI thread, before opening a system page. */
static struct {
	const char *name;
	lv_event_cb_t callback;
} actions[16];
static unsigned action_count;

int loader_action(const char *name, lv_event_cb_t callback)
{
	if (!name || !*name || !callback || action_count == DC_ARRAY_SIZE(actions))
		return -1;
	for (unsigned i = 0; i < action_count; i++)
		if (!strcmp(actions[i].name, name))
			return -1;
	actions[action_count].name = name;
	actions[action_count++].callback = callback;
	return 0;
}

static bool attach(lv_obj_t *obj, struct app_events *a, const char *name, const char *data,
		   lv_event_code_t event, uint32_t code)
{
	struct sender *s;

	if (!a) {
		for (unsigned i = 0; i < action_count; i++)
			if (!strcmp(name, actions[i].name))
				return lv_obj_add_event_cb(obj, actions[i].callback, event,
							   (void *)data) != NULL;
		return false;
	}
	if (!a->events)
		return false;
	s = lv_malloc_zeroed(sizeof(*s));
	if (!s)
		return false;
	s->events = a->events;
	s->ev.code = code;
	strcpy(s->ev.callback, name);
#if CONFIG_JANUS_APP_EVENT_DATA_MAX > 0
	if (data)
		strcpy(s->ev.user_data, data);
#endif
	if (!lv_obj_add_event_cb(obj, lv_event_free_user_data_cb, LV_EVENT_DELETE, s)) {
		lv_free(s);
		return false;
	}
	return lv_obj_add_event_cb(obj, send, event, s) != NULL;
}

bool plan_events(const struct ui_node *node, lv_obj_t *obj, const char *component)
{
	static const struct {
		enum ui_key key;
		lv_event_code_t event;
		uint32_t code;
	} events[] = {
		{ UI_ON_TAP, LV_EVENT_CLICKED, RTM_EVENT_CLICKED },
		{ UI_ON_PRESS, LV_EVENT_PRESSED, RTM_EVENT_PRESSED },
		{ UI_ON_RELEASE, LV_EVENT_RELEASED, RTM_EVENT_RELEASED },
		{ UI_ON_HOLD, LV_EVENT_LONG_PRESSED, RTM_EVENT_LONG_PRESSED },
		{ UI_ON_CHANGE, LV_EVENT_VALUE_CHANGED, RTM_EVENT_VALUE_CHANGED },
	};

	for (unsigned i = 0; i < DC_ARRAY_SIZE(events); i++) {
		const char *name = ui_text(node, events[i].key);

		if (name && !attach(obj, app_of(component), name, ui_text(node, UI_DATA),
				    events[i].event, events[i].code))
			return false;
	}
	return true;
}
