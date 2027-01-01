# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JBM's regions, model and choice at power-on (jbm/guard/region.c, jbm/watch/model.c,
# jbm/start/recovery.c), when its screen goes dark (jbm/front/rest.c) and the charger's current with
# it (jbm/front/screen_power.c, over a charger of the test's own), on the flash as JBM has it, but
# for the log, which test.overlay makes reach past the watch's own firmware

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/jbm.conf)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../jbm EXTRA_DTC_OVERLAY_FILE)
list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/test.overlay)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(jbm_test)

set(jbm ${CMAKE_CURRENT_LIST_DIR}/../../jbm)
target_sources(app PRIVATE main.c ${jbm}/guard/region.c ${jbm}/guard/bytes.c
                           ${jbm}/guard/chip.c
                           ${jbm}/watch/model.c ${jbm}/watch/devinfo.c
                           ${jbm}/watch/vendor.c ${jbm}/start/recovery.c
                           ${jbm}/front/rest.c ${jbm}/front/screen_power.c
                           ${jbm}/jobs/takeover/devinfo_write.c ../common/check.c
                           ../common/exit.c)
target_include_directories(app PRIVATE ${jbm}/guard/include ${jbm}/watch/include
                           ${jbm}/start/include ${jbm}/front/include ${jbm}/session/include
                           ${jbm}/jobs/takeover)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_boot janus_dfu janus_drivers janus_osal)
