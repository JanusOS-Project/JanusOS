# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Host tools for QEMU flash files. The image builder prepares /sys and
# janus_bootcheck models the boot loader using JBM's selection code.

cmake_minimum_required(VERSION 3.20)
project(janus_sysflash C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# hal_sifli's hal/, for sifli_bbm (sysflash_bbm.c), the firmware's; the boot check has
# its own model of the boot loader
set(JANUS_HAL_SIFLI "" CACHE PATH "hal_sifli's hal directory")

add_executable(janus_sysflash sysflash_tool.c sysflash.c sysflash_bbm.c sifli_bbm_host.c)
target_compile_options(janus_sysflash PRIVATE -Wall -Wextra -Wmissing-prototypes
                       -Werror=implicit-function-declaration
                       -iquote${CMAKE_CURRENT_SOURCE_DIR}/../../drivers/flash/sifli_shim
                       -iquote${JANUS_HAL_SIFLI}/include -isystem${JANUS_HAL_SIFLI}/src)
# The boot loader's model is JBM's too (jbm/vendor)
add_executable(janus_bootcheck bootcheck.c ../../jbm/vendor/vendor_boot.c)
target_include_directories(janus_bootcheck PRIVATE ../../jbm/vendor)
target_compile_options(janus_bootcheck PRIVATE -Wall -Wextra -Wmissing-prototypes
                       -Werror=implicit-function-declaration)
