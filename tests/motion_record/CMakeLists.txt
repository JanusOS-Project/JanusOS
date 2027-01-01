# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The recorder of movement and touches on QEMU: its packing, its window of the fake NAND and its
# service, with the overlays of main/ that say what may be written.

cmake_minimum_required(VERSION 3.20.0)
set(root ${CMAKE_CURRENT_LIST_DIR}/../..)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/record.conf)
include(${root}/cmake/janus_app_board.cmake)
janus_app_board_overlay(${root}/main EXTRA_DTC_OVERLAY_FILE)
# What testcase.yaml asks for: one of main/'s overlays, or one of a chip it must leave alone
if(NOT TEST_OVERLAY)
    set(TEST_OVERLAY ${root}/main/record.overlay)
endif()
get_filename_component(overlay ${TEST_OVERLAY} ABSOLUTE BASE_DIR ${CMAKE_CURRENT_LIST_DIR})
list(APPEND EXTRA_DTC_OVERLAY_FILE ${root}/main/replay.overlay
     ${root}/main/ram_image.overlay ${overlay})
list(APPEND EXTRA_ZEPHYR_MODULES ${root})
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(motion_record_test)

target_sources(app PRIVATE main.c decode.c ../common/exit.c)
if(TEST_CUT)
    target_sources(app PRIVATE test_cut.c)
    target_compile_definitions(app PRIVATE TEST_CUT)
else()
    target_sources(app PRIVATE test_window.c)
    if(CONFIG_JANUS_RECORD_DAY AND NOT TEST_REFUSED)
        # The simulated step sensor, which the devicetree has
        target_sources(app PRIVATE test_pack.c test_service.c ${root}/drivers/sensor/sim_health.c)
    endif()
endif()
if(TEST_REFUSED)
    target_compile_definitions(app PRIVATE TEST_REFUSED=${TEST_REFUSED})
endif()
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_drivers janus_services janus_trace)
target_include_directories(app PRIVATE ${root}/services)
include(${CMAKE_CURRENT_LIST_DIR}/../common/version.cmake)
