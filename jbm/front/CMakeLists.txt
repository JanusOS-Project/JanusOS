# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JBM's front: the screen and the web page, which read the session's view and give its answers;
# the gui thread and the ports' calls of it; the charger's current as the screen goes on and off.

janus_add_layer(jbm_front DEPS janus_jbm_session janus_link janus_dfu janus_lvgl
                janus_osal janus_screen)
# The port's gui (ports/port.h)
target_include_directories(janus_jbm_front PRIVATE ${janus_root}/ports)
