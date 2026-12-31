# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# What a watch test that is a table of steps needs in the link and in the one file that calls
# it: the step runner, watch_steps.c, and the table JANUS_TEST_RAM_STEPS names,
# steps/<name>.c, which defines ws_table (watch_steps.h). main/CMakeLists.txt has checked the
# name and the configuration; none of this is in a default image.

target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/watch_steps.c
                           ${CMAKE_CURRENT_LIST_DIR}/steps/${JANUS_TEST_RAM_STEPS}.c)
# main.c polls the runner (JANUS_TEST_RAM_STEPS is this option, not a Kconfig symbol)
get_filename_component(main_c ${CMAKE_CURRENT_LIST_DIR}/../../main/main.c ABSOLUTE)
set_source_files_properties(${main_c} PROPERTIES COMPILE_DEFINITIONS JANUS_TEST_RAM_STEPS=1)

# The language of a speed table (main/CMakeLists.txt), for the runner, which sets it, and for the
# table, whose texts are in it
if(NOT JANUS_TEST_STEPS_LANGUAGE STREQUAL "")
    string(COMPARE EQUAL "${JANUS_TEST_STEPS_LANGUAGE}" zh steps_chinese)
    set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/watch_steps.c
                                ${CMAKE_CURRENT_LIST_DIR}/steps/${JANUS_TEST_RAM_STEPS}.c
                                PROPERTIES COMPILE_DEFINITIONS
                                "JANUS_TEST_LANGUAGE=\"${JANUS_TEST_STEPS_LANGUAGE}\";JANUS_TEST_CHINESE=${steps_chinese}")
endif()

# The one table that sets the watch's clock, settings_time_set, does so only in an image configured
# with how far that clock is off, the host's time less the watch's in seconds, to put it right
# afterwards; the time of the configuration tells it a correction that cannot be right
set(JANUS_TEST_RTC_CORRECTION "" CACHE STRING
    "For the watch test settings_time_set: the host's time less the watch's, in seconds")
if(NOT JANUS_TEST_RTC_CORRECTION STREQUAL "")
    if(NOT JANUS_TEST_RAM_STEPS STREQUAL "settings_time_set")
        message(FATAL_ERROR "JANUS_TEST_RTC_CORRECTION is for the watch test settings_time_set, "
                            "not '${JANUS_TEST_RAM_STEPS}'")
    endif()
    if(NOT JANUS_TEST_RTC_CORRECTION MATCHES "^-?[0-9]+$")
        message(FATAL_ERROR "JANUS_TEST_RTC_CORRECTION is '${JANUS_TEST_RTC_CORRECTION}', "
                            "not a number of seconds")
    endif()
    string(TIMESTAMP configured "%s" UTC)
    set_source_files_properties(
        ${CMAKE_CURRENT_LIST_DIR}/steps/settings_time_set.c PROPERTIES COMPILE_DEFINITIONS
        "JANUS_TEST_RTC_CORRECTION=(${JANUS_TEST_RTC_CORRECTION});JANUS_TEST_CONFIGURED=${configured}u")
endif()

# The one table that plays the phone, music, has the covers of the simulator's, and a Chinese title
# only in an image with the font for it. The table cannot look for the font's files itself: those of
# the flash are found too, and not used (docs/development/ram-image.md)
if(JANUS_TEST_RAM_STEPS STREQUAL "music")
    target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../main/sim/fake_cover.c)
    if("noto-sans-sc" IN_LIST JANUS_RAM_IMAGE_SKIP_FONTS)
        set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/steps/music.c PROPERTIES
                                    COMPILE_DEFINITIONS JANUS_TEST_WITHOUT_HAN=1)
    endif()
endif()

# Every call the haptics service makes into its backend, and every event wm_input() hands on to the
# layer on top (layer_input()), reaches the runner's wrapper first, which notes it and forwards it
# exactly once: the calls the motor timing test wraps (haptics_replay.cmake), which is why an image holds one of the two.
# app is a static library (libapp.a): its own link options never reach the executable, so these
# are interface options, which every link of app carries.
target_link_options(app INTERFACE
                    LINKER:--wrap=haptics_hw_start
                    LINKER:--wrap=haptics_hw_started
                    LINKER:--wrap=haptics_hw_stop
                    LINKER:--wrap=layer_input)
