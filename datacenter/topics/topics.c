// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The table of every topic, in domain order.
 */
#include "datacenter/topics/topics.h"

const struct dc_topic *const dc_topics[] = {
	&dc_time_clock,		 &dc_time_set,
	&dc_time_set_local,	 &dc_time_zone,
	&dc_power_battery,	 &dc_power_profile,
	&dc_power_saver,	 &dc_power_alert,
	&dc_power_saver_set,	 &dc_health_hr,
	&dc_health_steps,	 &dc_health_history,
	&dc_health_hr_measure,	 &dc_health_hr_start,
	&dc_health_raise,	 &dc_health_turn,
	&dc_health_lower,	 &dc_health_sat,
	&dc_health_goal,	 &dc_notify_summary,
	&dc_notify_arrived,	 &dc_notify_ids,
	&dc_notify_item,	 &dc_notify_dismiss,
	&dc_phone_link,		 &dc_phone_features,
	&dc_phone_music,	 &dc_phone_pairing,
	&dc_phone_locate,	 &dc_phone_pair_reply,
	&dc_phone_forget,	 &dc_phone_locate_stop,
	&dc_phone_find,		 &dc_phone_music_ctl,
	&dc_phone_music_follow,	 &dc_phone_cover,
	&dc_phone_cover_read,	 &dc_input_key,
	&dc_system_screen,	 &dc_system_reboot,
	&dc_system_device,	 &dc_system_boot_manager,
	&dc_system_storage,	 &dc_system_storage_refresh,
	&dc_haptics_play,	 &dc_haptics_score,
	&dc_settings_display,	 &dc_settings_keys,
	&dc_settings_time,	 &dc_settings_locale,
	&dc_settings_device,	 &dc_settings_health,
	&dc_settings_sit,	 &dc_settings_display_set,
	&dc_settings_keys_set,	 &dc_settings_time_set,
	&dc_settings_locale_set, &dc_settings_device_set,
	&dc_settings_health_set, &dc_settings_sit_set,
	&dc_face_clock,		 &dc_face_watchface,
	&dc_face_watchface_set,
};

const size_t dc_topic_count = DC_ARRAY_SIZE(dc_topics);
