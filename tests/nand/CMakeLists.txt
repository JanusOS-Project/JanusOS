# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The fake NAND test, on the flash of the firmware: the board's.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# On top of them, the flash
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/nand.conf)
# The fake NAND and the flash over it, the board's, without JanusOS's file systems, as JBM
# (jbm/) has them: so no /sys put into the flash file before the board starts, which the fake
# NAND then makes itself; and a block bad from the factory
set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/nand.overlay)
# sifli_bbm's spare blocks not writable (testcase.yaml)
if(TEST_NO_SWAP)
    list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/no_swap.overlay)
endif()
if(TEST_LARGE_NAND)
    list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/large.overlay)
endif()
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(nand_test)

target_sources(app PRIVATE main.c test_bbm.c test_early.c test_no_table.c test_unlisted.c
               test_user.c ../common/exit.c)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_drivers)
