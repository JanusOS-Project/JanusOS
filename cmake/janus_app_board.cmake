# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# An application's own files for the board being built for, in its boards/: the one of the most
# qualified name there is, as Zephyr looks for <board>.conf and .overlay there, the board's name
# with its qualifiers and "/" made "_", the last qualifier dropped while none is found.

# janus_app_board_file(<app directory> <extension> <variable>): the file, or "" if it has none
function(janus_app_board_file app ext var)
    string(REGEX REPLACE "@[^/]*" "" name "${BOARD}")
    string(REPLACE "/" "_" name "${name}")
    set(${var} "" PARENT_SCOPE)
    while(name)
        if(EXISTS ${app}/boards/${name}.${ext})
            set(${var} ${app}/boards/${name}.${ext} PARENT_SCOPE)
            return()
        endif()
        if(NOT name MATCHES "_")
            return()
        endif()
        string(REGEX REPLACE "_[^_]*$" "" name "${name}")
    endwhile()
endfunction()

# janus_app_board_extra(<app directory> <extension> <variable>): the file an application adds
# itself, for a board whose variant has no files of its own yet: Zephyr looks for the board's name
# with every qualifier and with its first qualifier dropped, as hk10promax_sf32lb525uc6_plus.conf
# and hk10promax_plus.conf, and finds neither; this goes on to the last, to hk10promax.conf. ""
# when Zephyr finds one of its own, which it would then add itself, the file added twice
function(janus_app_board_extra app ext var)
    set(${var} "" PARENT_SCOPE)
    string(REGEX REPLACE "@[^/]*" "" name "${BOARD}")
    string(REPLACE "/" "_" full "${name}")
    string(REPLACE "/" ";" parts "${name}")
    list(GET parts 0 base)
    list(LENGTH parts n)
    set(short "${base}")
    if(n GREATER 1)
        # Zephyr's shortened name: the board's, its first qualifier dropped
        list(REMOVE_AT parts 0)
        list(REMOVE_AT parts 0)
        string(REPLACE ";" "_" rest "${parts}")
        if(rest)
            set(short "${base}_${rest}")
        endif()
    endif()
    if(EXISTS ${app}/boards/${full}.${ext} OR EXISTS ${app}/boards/${short}.${ext})
        return()
    endif()
    janus_app_board_file(${app} ${ext} file)
    set(${var} "${file}" PARENT_SCOPE)
endfunction()

# janus_app_board_overlay(<app directory> <list>): its overlay added to <list>, for the tests that
# run on what main/ or jbm/ has, such as main/'s file systems; nothing if it has none
function(janus_app_board_overlay app list)
    janus_app_board_file(${app} overlay file)
    if(file)
        set(${list} ${${list}} ${file} PARENT_SCOPE)
    endif()
endfunction()
