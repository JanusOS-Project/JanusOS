# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Sensor drivers selected by the board, or by the overlay of a test image.

if(CONFIG_SENSOR_SC7A20H)
    zephyr_library_named(janus_sc7a20h)
    zephyr_library_sources(sc7a20h.c)
    zephyr_library_include_directories(../include)
endif()
if(CONFIG_SENSOR_BD1688)
    zephyr_library_named(janus_bd1688)
    zephyr_library_sources_ifndef(CONFIG_SENSOR_BD1688_DARK bd1688.c)
    zephyr_library_sources_ifdef(CONFIG_SENSOR_BD1688_DARK bd1688_dark.c)
    zephyr_library_sources_ifdef(CONFIG_EMUL_BD1688 emul_bd1688.c)
    zephyr_library_include_directories(../include)
endif()
if(CONFIG_SENSOR_SIM_PULSE)
    zephyr_library_named(janus_sim_pulse)
    zephyr_library_sources(sim_pulse.c)
    zephyr_library_include_directories(../include)
endif()
if(CONFIG_SENSOR_ACCEL_REPLAY)
    zephyr_library_named(janus_accel_replay)
    zephyr_library_sources(accel_player.c accel_replay.c)
    zephyr_library_include_directories(../include)
endif()
