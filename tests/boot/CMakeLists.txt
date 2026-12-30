# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The boot record's test, on the flash of the firmware: the board's, with JanusOS's file
# systems (main/boards/); and the boot state's, in retained memory (state.overlay).

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/boot.conf)
# The flash and its partitions, as the firmware has them
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/state.overlay)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(boot_test)

target_sources(app PRIVATE main.c test_rec.c test_select.c test_place.c test_version.c test_state.c ../common/exit.c)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
# The fake NAND makes a page unreadable (janus/drivers/sim_nand.h)
target_link_libraries(app PRIVATE janus_boot janus_drivers)
