# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Inspect undefined symbols, including calls via transitive headers.
file(STRINGS "${manifest}" linked)
function(check_wm directory forbidden)
    set(objects ${linked})
    list(FILTER objects INCLUDE REGEX "/janus_wm[.]dir/([.]/)?${directory}/")
    if(NOT objects)
        message(FATAL_ERROR "No WM objects in ${directory}")
    endif()
    execute_process(COMMAND "${nm}" -u ${objects} OUTPUT_VARIABLE uses COMMAND_ERROR_IS_FATAL ANY)
    if(uses MATCHES "[ \t]U[ \t]+(${forbidden})_[A-Za-z0-9_]+")
        message(FATAL_ERROR "${directory} crosses WM ownership boundary with ${CMAKE_MATCH_0}")
    endif()
endfunction()

check_wm(app_manager "pm|root|nav|launcher|lv|layer|gui")
check_wm(page_manager "am|root|nav|launcher|rtm")
check_wm(root "am|pm|nav|launcher|rtm|apps")
check_wm(navigation "rtm|launcher")
if(linked MATCHES "/janus_wm[.]dir/([.]/)?launcher/")
    check_wm(launcher "am|pm|root|rtm")
endif()
