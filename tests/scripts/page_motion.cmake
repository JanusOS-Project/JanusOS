# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Runs the mps2 firmware with page_motion.bridge, as the qemu_page_motion test's command, and holds
# what the board saw of each movement (ports/mps2/finger.c) against limits that are the same for
# every page: a page follows whatever it is and whoever made it. QEMU counts instructions, and an
# instruction takes four times as long here as in the other tests, so that drawing takes about as
# long as on the watch: a frame of a slide 13 ms, the two pages 22 to 43 ms. The limits leave room for
# more work, but not for drawing a page as the slide starts or under the finger, nor for a finger
# that is seen only once it is a drag.
#   cmake -DBRIDGE=... -DFIRMWARE=... -DFLASH=... -DSCRIPT=... -P page_motion.cmake

cmake_minimum_required(VERSION 3.20.0)

# For a movement whose name ends so, else the last: the first frame with the page off its place, in
# ms after the touch, or after the lift for a tap; the page in it, in px, at least and at most; how
# far the finger is ahead of the page then; and at any time after. Where in a frame the finger lands
# is up to chance, so the first frame may be one later: at 1500 px/s the page then begins with 22 to
# 30 px in place of 7, as it does with 9 to 12 in place of 3 at 600
set(limits
    "slow$|54|1|8|8|8"
    "fast$|40|1|32|36|36"
    "tap$|36|20|80|0|0"
    ".|40|1|12|18|18")
# The movements of the script, and the time from a frame to the next in all of them
set(movements 20)
set(gap 26)

execute_process(COMMAND ${BRIDGE} --shift 4 --script ${SCRIPT} --flash ${FLASH} ${FIRMWARE}
                OUTPUT_VARIABLE out ERROR_VARIABLE out RESULT_VARIABLE rc TIMEOUT 110)
if(NOT rc EQUAL 0 OR NOT out MATCHES "page motion done\n")
    message(FATAL_ERROR "page_motion: the bridge gave ${rc}:\n${out}")
endif()
if(out MATCHES "unknown command|bad arguments|cannot|ZEPHYR FATAL ERROR|stopped answering")
    message(FATAL_ERROR "page_motion: a failure is reported:\n${out}")
endif()

# at_most(what value limit) and at_least(...): a line for each that is not
macro(at_most what value limit)
    if(${value} LESS 0 OR ${value} GREATER ${limit})
        string(APPEND bad "\npage_motion:   ${name}: ${what} is ${value}, more than ${limit}")
    endif()
endmacro()
macro(at_least what value limit)
    if(${value} LESS ${limit})
        string(APPEND bad "\npage_motion:   ${name}: ${what} is ${value}, less than ${limit}")
    endif()
endmacro()

set(bad "")
set(seen 0)
set(name "")
string(REPLACE "\n" ";" lines "${out}")
foreach(line IN LISTS lines)
    if(line MATCHES "^page motion [0-9]+ ([a-z0-9 ]+)")
        set(name "${CMAKE_MATCH_1}")
        continue()
    elseif(NOT line MATCHES "^finger: (drag|tap) ")
        continue()
    endif()
    math(EXPR seen "${seen} + 1")
    message("page_motion: ${name}: ${line}")
    foreach(key moved_ms page_px finger_px frames gap_ms lag_px)
        set(${key} 0)
        if(line MATCHES " ${key}=(-?[0-9]+)")
            set(${key} ${CMAKE_MATCH_1})
        endif()
    endforeach()
    foreach(limit IN LISTS limits)
        string(REPLACE "|" ";" limit "${limit}")
        list(GET limit 0 match)
        if(NOT name MATCHES "${match}")
            continue()
        endif()
        list(GET limit 1 moved)
        list(GET limit 2 least)
        list(GET limit 3 most)
        list(GET limit 4 behind)
        list(GET limit 5 lag)
        at_most("the first frame that moves, in ms," ${moved_ms} ${moved})
        at_least("the page in it, in px," ${page_px} ${least})
        at_most("the page in it, in px," ${page_px} ${most})
        if(NOT name MATCHES "tap$")
            math(EXPR ahead "${finger_px} - ${page_px}")
            at_most("the finger before it, in px," ${ahead} ${behind})
            at_most("the finger before the page, in px," ${lag_px} ${lag})
        endif()
        at_least("the number of frames" ${frames} 5)
        at_most("the time between frames, in ms," ${gap_ms} ${gap})
        break()
    endforeach()
endforeach()
if(NOT seen EQUAL movements)
    string(APPEND bad "\npage_motion:   ${seen} movements seen, not ${movements}")
endif()
if(bad)
    message(FATAL_ERROR "page_motion: a page does not follow as it should:${bad}")
endif()
