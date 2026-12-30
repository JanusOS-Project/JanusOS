# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Runs the mps2 firmware with crown_pages.bridge, as the qemu_crown_pages test's command, and
# checks what that test's pass and failure patterns did, with one thing more: the pulses the
# haptics service is asked to play, each in the window of the crown event that asked for it. The
# script echoes a marker before each event and waits for it, so the console falls into windows
# from one marker to the next, and a window holds the board's echo of its event and the pulses
# the service plays for it, before or after that echo, and nothing else does. The hello3 pages'
# are an edge as the content of its home page, which fits, is pulled past its end, and none for
# the next pull; a detent or more down its second page, felt as the content passes them; the
# page's end, last, on the way past it; and one for the day of its pickers page. The launcher's
# turns come to four: a detent for the two pairs of phases, a detent for the turn to the
# overview's end, one edge for the first turn on into it and none for the second, and a detent
# for the turn back.
#   cmake -DBRIDGE=... -DFIRMWARE=... -DFLASH=... -DSCRIPT=... -DCHECK=... -DFAIL=...
#         -P crown_pages.cmake

# Pins the policy version: a -P script has none of its own, and under CMP0007's old behavior
# list() drops the empty fields the windows below end with
cmake_minimum_required(VERSION 3.20.0)

execute_process(COMMAND ${BRIDGE} --script ${SCRIPT} --flash ${FLASH} ${FIRMWARE}
                OUTPUT_VARIABLE out ERROR_VARIABLE out RESULT_VARIABLE rc TIMEOUT 80)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "crown_pages: the bridge gave ${rc}:\n${out}")
endif()
if(NOT out MATCHES "${CHECK}")
    message(FATAL_ERROR "crown_pages: a milestone is missing:\n${out}")
endif()
if(out MATCHES "${FAIL}")
    message(FATAL_ERROR "crown_pages: a failure is reported:\n${out}")
endif()

# Each window, from the marker the script echoes to the next: the marker, the line the board
# echoes for the event sent after it, and the pulse the service is asked to play there, if any.
# With a + after it at least one is asked for, the last of them that one and any other a detent:
# how many of a long turn's a motor can tell apart is a matter of ms
set(windows
    "crown pages 1 face|crown turn 1 4: root ignored|"
    "crown pages 2 home end|crown turn 1 4: root taken|edge"
    "crown pages 3 home end again|crown turn 1 4: root taken|"
    "crown pages 4 list|crown turn 2 8: app taken|detent+"
    "crown pages 5 list end|crown turn 40 80: app taken|edge+"
    "crown pages 6 day|crown turn 1 4: app taken|detent"
    "crown pages 7 press|crown press: app taken|"
    "crown pages 8 launcher zoom|crown turn 0 2: launcher ignored|"
    "crown pages 9 launcher zoom|crown turn 0 2: launcher taken|detent"
    "crown pages 10 launcher overview|crown turn -9 -36: launcher taken|detent"
    "crown pages 11 launcher stop|crown turn -1 -4: launcher taken|edge"
    "crown pages 12 launcher stop|crown turn -1 -4: launcher taken|"
    "crown pages 13 launcher back|crown turn 1 4: launcher taken|detent"
    "crown pages done||")

# Each line of the console goes to the window of the last marker before it: 0 before the first,
# then 1 to 14, from each marker to the next
string(REPLACE "\n" ";" lines "${out}")
set(w 0)
foreach(line IN LISTS lines)
    if(line MATCHES "(crown pages [a-z0-9 ]+)")
        math(EXPR w "${w} + 1")
        set(marker_${w} "${CMAKE_MATCH_1}")
    elseif(line MATCHES "(crown (turn|press)[ -0-9]*: [a-z]+ (taken|ignored))")
        set(echo_${w} "${echo_${w}};${CMAKE_MATCH_1}")
    elseif(line MATCHES "svc_haptics: play ([a-z]+)")
        set(pulse_${w} "${pulse_${w}};${CMAKE_MATCH_1}")
    endif()
endforeach()

# Each window as the console had it, and where that is not its entry above
set(i 0)
set(trace "crown_pages: each window's marker, echo and pulse:")
set(bad "")
foreach(window IN LISTS windows)
    math(EXPR i "${i} + 1")
    string(REPLACE "|" ";" window "${window}")
    list(GET window 0 marker)
    list(GET window 1 echo)
    list(GET window 2 pulse)
    set(pulses "${pulse_${i}}")
    if(pulse MATCHES "^(.*)[+]$")
        set(pulse "${CMAKE_MATCH_1}")
        string(REGEX REPLACE "^(;detent)+(;${pulse})$" "\\2" pulses "${pulses}")
    endif()
    string(REGEX REPLACE ";+$" "" want "${marker};${echo};${pulse}")
    set(got "${marker_${i}}${echo_${i}}${pulses}")
    string(REPLACE ";" " | " shown "${got}")
    string(APPEND trace "\ncrown_pages: ${i} ${shown}")
    if(NOT "${got}" STREQUAL "${want}")
        string(REPLACE ";" " | " shown "${want}")
        string(APPEND bad "\ncrown_pages:   window ${i} should be ${shown}")
    endif()
endforeach()
message("${trace}")
if(NOT w EQUAL 14 OR NOT "${echo_0}${pulse_0}" STREQUAL "")
    string(APPEND bad "\ncrown_pages:   ${w} markers, not 14, or before the first: "
                         "${echo_0}${pulse_0}")
endif()
if(bad)
    message(FATAL_ERROR "crown_pages: an echo or pulse is not in its window:${bad}")
endif()

string(REGEX MATCHALL "svc_haptics: play [A-Za-z0-9_]+" plays "${out}")
string(REGEX REPLACE "svc_haptics: play " "" plays "${plays}")
string(REPLACE ";" ", " plays "${plays}")
message("crown_pages: the service was asked to play: ${plays}")
