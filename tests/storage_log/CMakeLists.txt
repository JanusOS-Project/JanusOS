# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The storage subsystem's logs, on the simulator's NAND and the firmware's littlefs.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# On top of them, the storage as tests/services has it, and its logs
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../services/services.conf
                    ${CMAKE_CURRENT_LIST_DIR}/storage_log.conf)
# The flash and its partitions, as the firmware has them
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
# A /user of a few blocks, which can be filled up, but for the test of what an append costs
if(NOT TEST_LOG STREQUAL "cost")
    list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/small_user.overlay)
endif()
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(storage_log_test)

target_sources(app PRIVATE harness.c ../common/exit.c)
# What testcase.yaml asks for: the power cut in each step, what an append costs, or the rest
if(TEST_LOG STREQUAL "cut")
    target_sources(app PRIVATE test_cut.c)
elseif(TEST_LOG STREQUAL "cost")
    target_sources(app PRIVATE test_cost.c)
else()
    target_sources(app PRIVATE test_log.c)
endif()
if(TEST_LOG STREQUAL "later")
    target_compile_definitions(app PRIVATE TEST_USER_LATER)
endif()
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_storage janus_datacenter janus_osal janus_drivers)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../services
                           ${CMAKE_CURRENT_SOURCE_DIR}/../../services/include)
# What littlefs asks of the flash goes through the harness, which counts it and makes it fail; so
# does the storage's erase of the volume, which it can have fail, or slow down a block's write
foreach(fn flash_area_read flash_area_write flash_area_flatten sto_be_erase sto_be_log_append)
    zephyr_link_libraries(-Wl,--wrap=${fn})
endforeach()
