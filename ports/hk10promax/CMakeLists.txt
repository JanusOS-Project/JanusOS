# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Runtime idle with an always-on timer.

target_sources_ifdef(CONFIG_PM_POLICY_CUSTOM app PRIVATE power.c)
if(CONFIG_JANUS_TIMER_IDLE)
    target_sources(app PRIVATE pm/edges.c pm/idle.c)
    target_sources_ifdef(CONFIG_SF32LB52X_DEEP_SLEEP app PRIVATE pm/retention.c)
    target_sources_ifdef(CONFIG_JANUS_STANDBY_AUDIT app PRIVATE pm/audit.c)
    if(CONFIG_BT_SF32LB AND (CONFIG_JANUS_POWER_STATS OR CONFIG_JANUS_CONTROLLER_SLEEP))
        target_sources(app PRIVATE pm/controller.c)
    endif()
endif()
