# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The accelerometer after a power-off, on QEMU.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/motion_power.conf)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/motion_power.overlay)
# The bus's binding
list(APPEND DTS_ROOT ${CMAKE_CURRENT_LIST_DIR})
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(motion_power_test)
target_sources(app PRIVATE main.c ../common/check.c ../common/exit.c)
target_link_libraries(app PRIVATE janus_drivers janus_services janus_power janus_motion_algorithms)
target_include_directories(app PRIVATE ../../services)
# The services' system/device takes the version from the program
include(${CMAKE_CURRENT_LIST_DIR}/../common/version.cmake)
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
