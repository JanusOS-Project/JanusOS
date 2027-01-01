# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The heart rate's backend (services/health/zephyr/heart.c) with both drivers and the
# accelerometer's collector, against emulated chips.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/heart.conf)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/heart.overlay)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(heart_test)

target_sources(app PRIVATE main.c accel.c ../common/check.c ../common/exit.c)
target_link_libraries(app PRIVATE janus_drivers janus_services janus_power)
target_include_directories(app PRIVATE ../../services)
if(HEART_ABSENT)
    target_compile_definitions(app PRIVATE HEART_ABSENT)
endif()
# The services' system/device takes the version from the program
include(${CMAKE_CURRENT_LIST_DIR}/../common/version.cmake)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
