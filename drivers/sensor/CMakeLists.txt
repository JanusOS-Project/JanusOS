# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Sensor drivers selected by the board, or by the overlay of a test image.

if(CONFIG_SENSOR_SC7A20H)
    zephyr_library_named(janus_sc7a20h)
    zephyr_library_sources(sc7a20h.c)
    zephyr_library_include_directories(../include)
endif()
if(CONFIG_SENSOR_ACCEL_REPLAY)
    zephyr_library_named(janus_accel_replay)
    zephyr_library_sources(accel_player.c accel_replay.c)
    zephyr_library_include_directories(../include)
endif()
