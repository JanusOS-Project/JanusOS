# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Build the power recorder contract tests.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(power_monitor_test)
target_sources(app PRIVATE ../common/exit.c)
if(CONFIG_JANUS_POWER_HISTORY_INTERVAL_S)
  target_sources(app PRIVATE endurance.c)
  zephyr_link_libraries(-Wl,--wrap=osal_time_ms)
else()
  target_sources(app PRIVATE main.c)
endif()
target_link_libraries(app PRIVATE janus_trace)
