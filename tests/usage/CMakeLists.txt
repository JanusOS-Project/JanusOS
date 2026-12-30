# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Build the power diary's tests: with a clock, a CPU rate and threads of their own, or with the
# CPU's real waits.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/usage.conf)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(usage_test)
target_sources(app PRIVATE ../common/check.c ../common/exit.c)
# The diary's own state, to start each test from an empty one: trace/usage_core.h
target_include_directories(app PRIVATE ../../trace)
target_link_libraries(app PRIVATE janus_trace)
if(CONFIG_CPU_LOAD_BACKEND_IDLE_HOOK)
  # With the kernel's clock and threads, and the hooks a program has around the CPU's waits
  target_sources(app PRIVATE idle.c ../../main/power_idle.c)
else()
  target_sources(app PRIVATE main.c test_count.c test_store.c test_report.c)
  zephyr_link_libraries(-Wl,--wrap=osal_time_ms -Wl,--wrap=osal_thread_usage
                        -Wl,--wrap=osal_cpu_hz)
endif()
