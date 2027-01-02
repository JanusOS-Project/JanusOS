# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The services tests, on the flash of the firmware: the board's, with JanusOS's file
# systems (main/boards/).

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# On top of them, the services and their storage
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/services.conf)
# The flash and its partitions, as the firmware has them
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
# A board without the step sensor's alias (testcase.yaml)
if(TEST_NO_HEALTH_SENSOR)
    list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/no_health_sensor.overlay)
endif()
# The heart rate from its simulated sensor on, with the movement that goes with it (testcase.yaml)
if(TEST_HEART_SIM)
    list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/../../main/replay.overlay)
endif()
# The battery read as the watch's is: curves, averaging and smoothing (testcase.yaml)
if(TEST_POWER_CURVE)
    list(APPEND EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/power_curve.overlay)
    list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/power_curve.conf)
endif()
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(services_test)
if(TEST_NO_HEALTH_SENSOR)
    target_compile_definitions(app PRIVATE TEST_NO_HEALTH_SENSOR)
endif()
if(TEST_POWER_CURVE)
    target_compile_definitions(app PRIVATE TEST_POWER_CURVE)
endif()
if(TEST_HEART)
    target_compile_definitions(app PRIVATE TEST_HEART)
endif()

target_sources(app PRIVATE
    main.c
    test_storage.c
    test_core.c
    test_civil.c
    test_zones.c
    test_time.c
    test_settings.c
    test_power.c
    test_health.c
    test_history.c
    test_activity.c
    test_sit.c
    test_measure.c
    test_trial.c
    test_haptics.c
    test_score.c
    test_quiet.c
    test_device.c
    ../common/exit.c
    # The fake sensor health reads, as in the simulator's firmware
    ../../drivers/sensor/sim_health.c
    # The battery as the board powers on, and parts that do not come up, none here
    ../../ports/sim/sim_battery.c
)
# The heart rate's sensor and the pulse are fakes, in every other scenario that has the heart rate
if(TEST_HEART_SIM)
    target_compile_definitions(app PRIVATE TEST_HEART_SIM)
    target_sources(app PRIVATE test_heart_sim.c)
elseif(CONFIG_JANUS_HEART)
    target_sources(app PRIVATE test_heart.c)
    foreach(fn heart_hw_present heart_hw_start heart_hw_stop pulse_begin pulse_feed)
        zephyr_link_libraries(-Wl,--wrap=${fn})
    endforeach()
endif()
# What a subsystem of Zephyr's saves (testcase.yaml)
if(CONFIG_JANUS_STORAGE_SETTINGS)
    target_sources(app PRIVATE test_zephyr_settings.c)
endif()
# The usage service (testcase.yaml), with a stand-in for what it calls of the power diary
if(CONFIG_JANUS_USAGE)
    target_sources(app PRIVATE test_usage.c usage_fake.c)
    target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../trace/include)
    foreach(call clock close export stored failed import restored)
        zephyr_link_libraries(-Wl,--wrap=usage_${call})
    endforeach()
    if(CONFIG_JANUS_USAGE_SAVE)
        zephyr_link_libraries(-Wl,--wrap=sto_be_log_append)
    endif()
endif()
if(CONFIG_JANUS_HEALTH_HISTORY_SAVE)
    zephyr_link_libraries(-Wl,--wrap=sto_be_log_append)
endif()
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_services janus_datacenter janus_osal janus_drivers
                      janus_resources)
# The version system/device publishes, which test_device.c checks
include(${CMAKE_CURRENT_LIST_DIR}/../common/version.cmake)
# Private to the services: the tests call storage and core directly
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../services
                           ${CMAKE_CURRENT_SOURCE_DIR}/../../ports/sim)
# Storage's calls into its backend go through the tests' wrappers (main.c), which count them,
# make them fail or slow them down, and otherwise call the real backend; so do the time service's
# calls into its RTC, and everyone's osal_time_ms(), through test_time.c's; the haptics service's
# calls into its backend, the service's schedulings of its delayed work items, and everyone's
# dc_reply(), through test_haptics.c's; and the system service's reading of the device ID,
# through test_device.c's, which fakes one
foreach(fn sto_be_init sto_be_load sto_be_save sto_be_delete sto_be_erase sto_be_format
        sto_be_usage time_rtc_read time_rtc_write osal_time_ms haptics_hw_ready haptics_hw_start
        haptics_hw_stop osal_work_schedule dc_reply device_hw_id)
    zephyr_link_libraries(-Wl,--wrap=${fn})
endforeach()
# Left alone, storage must not try its writes again: test_trial.c counts its "trying again"
# lines, through printf()
if(EXTRA_CFLAGS MATCHES "TEST_USER_LATER")
    zephyr_link_libraries(-Wl,--wrap=printf)
endif()
