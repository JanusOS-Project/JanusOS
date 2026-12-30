# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The end to end test of the apps, as the firmware runs them.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# On top of them, the flash and littlefs, which mounts /sys as Zephyr starts, as tests/sys has
# them: the apps' pages are there
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../sys/sys.conf)
# LVGL as the firmware has it: the same memory, fonts and caches
list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../../main/lvgl.conf)
# The flash and its partitions, /sys among them, as the firmware has them
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../common/runtime.conf)
# Applications to run, which the firmware has none of
list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../apps/apps.conf)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(app_test)

target_sources(app PRIVATE test_app.c ../common/exit.c)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_wm janus_apps janus_gui janus_runtime janus_datacenter
                      janus_osal janus_lvgl)
# An LVGL assertion fails the test
include(${CMAKE_CURRENT_LIST_DIR}/../common/lvgl.cmake)
# The apps' memory, as the firmware has it
get_property(apps GLOBAL PROPERTY janus_apps_memory)
janus_app_memory(app ${apps})
target_sources_ifdef(CONFIG_JANUS_LIFECYCLE_TEST app PRIVATE ../support/lifecycle.c)
