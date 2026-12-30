# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The MPI2 NAND's driver and its early operations, the watch's own sources, on QEMU over a fake
# MPI2 with a fake chip on it: compiled here (driver.c, early.c), not as the board's driver.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/nand_mpi.conf)
set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/nand_mpi.overlay)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
# The fake clock's binding
list(APPEND DTS_ROOT ${CMAKE_CURRENT_LIST_DIR})
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(nand_mpi_test)

target_sources(app PRIVATE main.c fake_mpi.c driver.c early.c ../common/check.c ../common/exit.c)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_drivers)
target_include_directories(app PRIVATE ../common ${CMAKE_CURRENT_LIST_DIR}/../../drivers/nand)
# register.h's stand-in, ahead of every other, and hal_sifli's own registers of MPI2
target_include_directories(app BEFORE PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../drivers/flash/sifli_shim)
target_include_directories(app PRIVATE ${ZEPHYR_HAL_SIFLI_MODULE_DIR})
# The sources as a build for a watch's own test of a chip not known has them (testcase.yaml)
if(TEST_NOT_KNOWN)
    target_compile_definitions(app PRIVATE CONFIG_JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN=1)
endif()
