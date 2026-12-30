# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The HK10 Pro Max's first stage for an image in the PSRAM: sftool loads it into the SRAM as
# its stub, the PSRAM's driver sets it up, and it takes an image over the debug UART
# (tools/ramboot/send.py) and starts it (src/main.c). Nothing is written to the NAND:
#
#   west build -b hk10promax/sf32lb525uc6 -d build/stage1 tools/ramboot/stage1

cmake_minimum_required(VERSION 3.20.0)

set(janus_root ${CMAKE_CURRENT_LIST_DIR}/../../..)
list(APPEND EXTRA_ZEPHYR_MODULES ${janus_root})
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(ramboot_stage1)

target_sources(app PRIVATE src/main.c)
