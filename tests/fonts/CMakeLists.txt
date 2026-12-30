# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The test of the font catalog and resolver (gui/fonts/): fixtures of its own, and the system's
# catalog as the build puts it on /sys, its family.txt files made from assets/fonts/. The reader
# that gathers it from the volumes for the resource worker, gui/zephyr/font_catalog.c, is
# compiled in here as it is: it has no dependency beyond the catalog and resources/path.h.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# On top of them, the flash and littlefs, which mounts /sys as Zephyr starts, as tests/sys has
# them: the system's catalog is read from it
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../sys/sys.conf)
# The flash and its partitions, /sys among them, as the firmware has them
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(fonts_test)

target_sources(app PRIVATE
	main.c
	test_catalog.c
	test_reader.c
	test_system.c
	../common/check.c
	../common/exit.c
	${CMAKE_CURRENT_SOURCE_DIR}/../../gui/zephyr/font_catalog.c
)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
# janus_osal for malloc(), which littlefs takes and the common configuration leaves out;
# janus_resources for the reader's resources/path.h
target_link_libraries(app PRIVATE janus_gui_fonts janus_osal janus_resources)
# gui/fonts is private to the gui; it is tested on its own here
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../gui)
# The reader's calls into the file system, through the linker, so that test_reader.c counts the
# files a read opens, fails one with -EIO and sees where a stopped read ended
zephyr_link_libraries(-Wl,--wrap=fs_open -Wl,--wrap=fs_read -Wl,--wrap=fs_readdir)
# Two directories of /sys/fonts that are no families, each holding this one file: one of a plain
# name and one of a name too long for a family id; the reader passes over both, at the count's
# bound too
janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/sys DEST fonts/loose FILES readme.txt)
janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/sys
	DEST fonts/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa FILES readme.txt)
