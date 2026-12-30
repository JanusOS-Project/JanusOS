# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The compositor receives plain buffers and uses Zephyr device providers.

execute_process(COMMAND "${nm}" -u "${driver}" OUTPUT_VARIABLE uses
                COMMAND_ERROR_IS_FATAL ANY)
if(uses MATCHES "[ \t]U[ \t]+(HAL_|lv_)")
    message(FATAL_ERROR "EPIC device depends on vendor runtime or LVGL: ${CMAKE_MATCH_0}")
endif()

execute_process(COMMAND "${nm}" "${image}" OUTPUT_VARIABLE symbols
                COMMAND_ERROR_IS_FATAL ANY)
if(symbols MATCHES "[ \t]HAL_(EZIP|EPIC)_")
    message(FATAL_ERROR "Image links the vendor graphics runtime")
endif()
