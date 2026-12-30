# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Build the gauge PM tests.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/gauge.overlay)
list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/gauge.conf)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gauge_pm_test)
target_sources(app PRIVATE main.c ../common/exit.c)
target_link_libraries(app PRIVATE janus_services janus_datacenter janus_osal janus_drivers)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../services)
# The services' system/device takes the version from the program
include(${CMAKE_CURRENT_LIST_DIR}/../common/version.cmake)
