# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The SPI NAND chips of hal_sifli's table as the MPI2 driver takes them: checked against the
# table itself, so hal_sifli's headers too, as drivers/nand/ includes them.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/nand_chip.conf)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(nand_chip_test)

target_sources(app PRIVATE main.c ../common/exit.c)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_drivers)
# The MPI2 driver's own table, tested here on its own
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../drivers/nand)
if(NOT CONFIG_SOC_FAMILY_SF32)
    target_include_directories(app BEFORE PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/../../drivers/flash/sifli_shim)
endif()
target_include_directories(app PRIVATE ${ZEPHYR_HAL_SIFLI_MODULE_DIR}/hal/include)
