# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Build the power policy tests.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/rates.overlay)
list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/policy.conf)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(power_policy_test)
target_sources(app PRIVATE main.c ../common/exit.c ../../ports/cpu_freq.c)

# The application needs kernel headers for Zephyr's PM APIs. Compile the
# generic rules independently so a platform include fails here.
add_library(power_rules_test STATIC rules.c)
add_dependencies(power_rules_test zephyr_generated_headers)
target_link_libraries(power_rules_test PRIVATE janus_power)
target_link_libraries(app PRIVATE janus_power power_rules_test)
if(CONFIG_JANUS_CPU_GOVERNOR)
  zephyr_link_libraries(-Wl,--wrap=cpu_load_get)
endif()
