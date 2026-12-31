# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# What every watch test needs of the configuration: a RAM image with its volatile user volume, but
# for a speed table in an image to install, the HK10 Pro Max+, its real motor, the Zephyr input
# thread its input callbacks run on, the haptics profile the tests judge pulses by, and a log that
# keeps main's info lines, in which each test reports. main/CMakeLists.txt calls this, once the
# configuration is known, for each such test it adds; what it checks beyond this is the test's own.
#
#   janus_watch_test_checks(<what>)
#
# <what> names the test in the messages, as the start of a sentence ("The haptics timing test").

function(janus_watch_test_checks what)
    if(NOT JANUS_RAM_IMAGE AND NOT JANUS_TEST_STEPS_INSTALLED)
        message(FATAL_ERROR "${what} is a test for a RAM image: "
                            "set JANUS_RAM_IMAGE=ON")
    endif()
    # Zephyr has split the board into its name and its qualifiers by now
    if(NOT "${BOARD}/${BOARD_QUALIFIERS}" STREQUAL "hk10promax/sf32lb525uc6/plus")
        message(FATAL_ERROR "${what} is for the HK10 Pro Max+ "
                            "(hk10promax/sf32lb525uc6/plus), not '${BOARD}/${BOARD_QUALIFIERS}'")
    endif()
    if(NOT CONFIG_HAPTICS OR NOT CONFIG_HAPTICS_GPIO_ERM)
        message(FATAL_ERROR "${what} times the real motor: HAPTICS_GPIO_ERM "
                            "is not in this configuration")
    endif()
    # The test's input callbacks run on the input thread, as the crown's do
    if(NOT CONFIG_INPUT OR NOT CONFIG_INPUT_MODE_THREAD)
        message(FATAL_ERROR "${what} enters through the Zephyr input thread: "
                            "INPUT_MODE_THREAD is not in this configuration")
    endif()
    if(NOT CONFIG_JANUS_HAPTICS_DETENT_MS EQUAL 20 OR NOT CONFIG_JANUS_HAPTICS_EDGE_MS EQUAL 40
       OR NOT CONFIG_JANUS_HAPTICS_INTERVAL_MS EQUAL 60)
        message(FATAL_ERROR "${what} times the real profile: "
                            "JANUS_HAPTICS_DETENT_MS, JANUS_HAPTICS_EDGE_MS and "
                            "JANUS_HAPTICS_INTERVAL_MS are ${CONFIG_JANUS_HAPTICS_DETENT_MS}, "
                            "${CONFIG_JANUS_HAPTICS_EDGE_MS} and "
                            "${CONFIG_JANUS_HAPTICS_INTERVAL_MS}, not 20, 40 and 60")
    endif()
    # The results are logged at info level through main's log module
    if(NOT CONFIG_JANUS_LOGRAM)
        message(FATAL_ERROR "${what} logs its results into the log RAM: "
                            "JANUS_LOGRAM is not in this configuration")
    endif()
    if(NOT CONFIG_JANUS_MAIN_LOG_LEVEL GREATER_EQUAL 3)
        message(FATAL_ERROR "${what} logs its results at info level through main: "
                            "JANUS_MAIN_LOG_LEVEL is ${CONFIG_JANUS_MAIN_LOG_LEVEL}, below 3")
    endif()
    # Z_LOG_CONST_LEVEL_CHECK() (zephyr/logging/log_core.h) compiles an info line in when
    # LOG_OVERRIDE_LEVEL is 3 or more, and otherwise, unless the override is 1, when the line is
    # within both JANUS_MAIN_LOG_LEVEL and LOG_MAX_LEVEL. IS_ENABLED() (zephyr/sys/util_internal.h)
    # takes the override as set only when it is the one value 1: an override of 1 compares the line
    # with the override alone, and 0, 2, 3 or 4 never stand in for main's level. What follows are
    # compile-time removals; the runtime filter comes after them.
    if(CONFIG_LOG_OVERRIDE_LEVEL EQUAL 1)
        message(FATAL_ERROR "${what} logs its results at info level, but "
                            "LOG_OVERRIDE_LEVEL is 1, the one value IS_ENABLED() takes as set, "
                            "so Z_LOG_CONST_LEVEL_CHECK() compiles the lines out, whatever "
                            "JANUS_MAIN_LOG_LEVEL (${CONFIG_JANUS_MAIN_LOG_LEVEL}) and "
                            "LOG_MAX_LEVEL (${CONFIG_LOG_MAX_LEVEL}) are")
    endif()
    if(NOT CONFIG_LOG_OVERRIDE_LEVEL GREATER_EQUAL 3
       AND NOT CONFIG_LOG_MAX_LEVEL GREATER_EQUAL 3)
        message(FATAL_ERROR "${what} logs its results at info level, but the "
                            "global log ceiling compiles them out: LOG_MAX_LEVEL is "
                            "${CONFIG_LOG_MAX_LEVEL}, below 3, and LOG_OVERRIDE_LEVEL "
                            "(${CONFIG_LOG_OVERRIDE_LEVEL}) is not 3 or more to keep them")
    endif()
    # Compiled in is not the same as logged. z_log_init() (subsys/logging/log_core.c) enables
    # every autostart backend at LOG_RUNTIME_DEFAULT_LEVEL, and log_backend_enable()
    # (subsys/logging/log_mgmt.c) makes that the filter of every source, main's included. With
    # runtime filtering off no level is set at all, so an absent filter is not a level of 0.
    if(CONFIG_LOG_RUNTIME_FILTERING AND DEFINED CONFIG_LOG_RUNTIME_DEFAULT_LEVEL
       AND CONFIG_LOG_RUNTIME_DEFAULT_LEVEL LESS 3)
        message(FATAL_ERROR "${what} logs its results at info level, compiled "
                            "in, but the startup filter drops them: LOG_RUNTIME_FILTERING is on "
                            "with LOG_RUNTIME_DEFAULT_LEVEL ${CONFIG_LOG_RUNTIME_DEFAULT_LEVEL}, "
                            "below 3")
    endif()
    # The test owns the input, the screen and the motor for its run
    if(CONFIG_JANUS_LAUNCHER_REPLAY OR CONFIG_JANUS_LIFECYCLE_TEST OR CONFIG_JANUS_PANEL_BENCHMARK
       OR CONFIG_JANUS_RESOURCE_EDITOR OR CONFIG_JANUS_EPIC_DRAW_TEST OR CONFIG_JANUS_EPIC_BENCHMARK
       OR (CONFIG_JANUS_TEST_FAULT_MS GREATER 0))
        message(FATAL_ERROR "${what} shares its run with no other replay, the "
                            "resource editor, an EPIC diagnostic or a deliberate boot fault")
    endif()
endfunction()
