# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JBM's start: what turned the watch on, the count of its starts and the way back (fallback.c),
# what this boot does, the keys held at power-on and the menu's reasons; bringing the screen and
# the link up for the session, and leaving JBM as it ends. Whole: fallback.c's count is an init
# function, found by its section.

janus_add_layer(jbm_start WHOLE_ARCHIVE
                DEPS janus_jbm_front janus_jbm_session janus_jbm_jobs janus_jbm_watch janus_jbm_guard
                     janus_boot janus_dfu janus_link janus_logram janus_drivers
                PRIVATE_DEPS zephyr_interface kernel)
# The port's display and exit (ports/port.h)
target_include_directories(janus_jbm_start PRIVATE ${janus_root}/ports)
