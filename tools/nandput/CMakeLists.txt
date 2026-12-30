# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# nandput: blocks of the NAND put back as a backup of the chip has them, raw, past sifli_bbm
# (main.c), for a watch whose bbm table a development run has spoiled; loaded from RAM, which
# the boot ROM does whatever the NAND holds (tools/ramboot):
#
#   tools/nandput/nandput.py BACKUP 992-995 -o blocks.put
#   west build -b hk10promax/sf32lb525uc6 tools/nandput -- -DNANDPUT_BLOCKS=$PWD/blocks.put
#
# It writes only when the host answers its question "write" (tools/ramboot/run.sh --write).

cmake_minimum_required(VERSION 3.20.0)
set(NANDPUT_BLOCKS ${CMAKE_CURRENT_LIST_DIR}/watch-table.put CACHE FILEPATH
    "The blocks to put back, made by nandput.py")
set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/watch.overlay)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(nandput)

target_sources(app PRIVATE main.c ../../tests/common/exit.c ../common/ask_write.c)
target_include_directories(app PRIVATE ../../tests/common ../common)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_drivers)
set(gen ${ZEPHYR_BINARY_DIR}/include/generated/nandput)
generate_inc_file_for_target(app ${NANDPUT_BLOCKS} ${gen}/blocks.inc)
target_include_directories(app PRIVATE ${gen})
