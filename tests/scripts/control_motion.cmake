# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Runs the mps2 firmware with control_motion.bridge, as the qemu_control_motion test's command, and
# holds what the board saw of each motion against limits and against the launcher's in the same run.
# As in page_motion.cmake an instruction takes four times as long here as in the other tests, so that
# drawing takes about as long as on the watch. What only calculates, half of what is done before the
# sheet, takes longer than there. The limits leave room for more work, but not for building the center
# at the press, for drawing it while it moves, nor for a key that is not used to begin with.
#   cmake -DBRIDGE=... -DFIRMWARE=... -DFLASH=... -DSCRIPT=... -P control_motion.cmake

cmake_minimum_required(VERSION 3.20.0)

# From the press to the sheet, in ms, with nothing ready and after a key that was down for 100 ms
set(at_once 260)
set(opens 140)
# From there to the first frame. As the center goes that is from the press, and what has changed under
# it is drawn before, a second hand or a minute: the budget of docs/architecture/performance.md
set(first 20)
set(first_goes 100)
# From a frame to the next, coming and going, which may skip one scan of the panel. Coming, half of the
# screen is darkened in a frame, by the CPU here and by the graphics chip on the watch, as it copies
set(gap 30)
set(gap_goes 36)
# Under a finger that draws it up from below, after 200 ms there, from its first point on
set(first_drawn 60)
# Under one as a wrist has it: the sheet from the touch on, when half of the drag's slop is for a slow
# one; and when its edge is under the finger for good. Its way in two frames is what it may be off
set(drawn 100)
set(caught 190)
set(motions 12)

execute_process(COMMAND ${BRIDGE} --shift 4 --script ${SCRIPT} --flash ${FLASH} ${FIRMWARE}
                OUTPUT_VARIABLE out ERROR_VARIABLE out RESULT_VARIABLE rc TIMEOUT 80)
if(NOT rc EQUAL 0 OR NOT out MATCHES "control motion done\n")
    message(FATAL_ERROR "control_motion: the bridge gave ${rc}:\n${out}")
endif()
if(out MATCHES "unknown command|bad arguments|cannot|given up|ZEPHYR FATAL ERROR|stopped answering")
    message(FATAL_ERROR "control_motion: a failure is reported:\n${out}")
endif()

# at_most(what value limit): a line if it is not, or was not seen
macro(at_most what value limit)
    if("${value}" STREQUAL "" OR "${value}" LESS 0 OR "${value}" GREATER ${limit})
        string(APPEND bad "\ncontrol_motion:   ${name}: ${what} is ${value}, more than ${limit}")
    endif()
endmacro()

set(bad "")
set(seen 0)
set(fewest 0)
set(name "")
set(after "")
string(REPLACE "\n" ";" lines "${out}")
foreach(line IN LISTS lines)
    if(line MATCHES "^control motion [0-9]+ ([a-z ]+)")
        set(name "${CMAKE_MATCH_1}")
        set(after "")
        continue()
    elseif(line MATCHES "control center opens after ([0-9]+) ms")
        set(after ${CMAKE_MATCH_1})
        continue()
    elseif(line MATCHES "^finger: swipe ")
        math(EXPR seen "${seen} + 1")
        message("control_motion: ${name}: ${line}")
        foreach(key moved_ms gap_ms on_ms)
            set(${key} -1)
            if(line MATCHES " ${key}=(-?[0-9]+)")
                set(${key} ${CMAKE_MATCH_1})
            endif()
        endforeach()
        at_most("the sheet in sight after the touch, in ms," "${moved_ms}" ${drawn})
        at_most("its edge under the finger for good, in ms after the touch," "${on_ms}" ${caught})
        at_most("the time between frames, in ms," "${gap_ms}" ${gap})
        continue()
    elseif(NOT line MATCHES "^finger: none first_ms=(-?[0-9]+) frames=([0-9]+) gap_ms=([0-9]+)")
        continue()
    endif()
    set(first_ms ${CMAKE_MATCH_1})
    set(frames ${CMAKE_MATCH_2})
    set(gap_ms ${CMAKE_MATCH_3})
    math(EXPR seen "${seen} + 1")
    message("control_motion: ${name}: ${after} ms, then ${line}")
    if(name MATCHES "^launcher .")
        # What it is held against: the launcher as it opens and closes
        if(NOT fewest OR frames LESS fewest)
            set(fewest ${frames})
        endif()
        continue()
    endif()
    if(name STREQUAL "finger")
        at_most("the first frame, in ms," "${first_ms}" ${first_drawn})
        at_most("the time between frames, in ms," "${gap_ms}" ${gap})
    elseif(name MATCHES "goes$")
        at_most("the first frame, in ms," "${first_ms}" ${first_goes})
        at_most("the time between frames, in ms," "${gap_ms}" ${gap_goes})
    else()
        if(name MATCHES "at once$")
            at_most("the sheet after the press, in ms," "${after}" ${at_once})
        else()
            at_most("the sheet after the press, in ms," "${after}" ${opens})
        endif()
        at_most("the first frame, in ms," "${first_ms}" ${first})
        at_most("the time between frames, in ms," "${gap_ms}" ${gap})
    endif()
    if(fewest EQUAL 0 OR frames LESS fewest)
        string(APPEND bad "\ncontrol_motion:   ${name}: ${frames} frames, the launcher ${fewest}")
    endif()
endforeach()
if(NOT seen EQUAL motions)
    string(APPEND bad "\ncontrol_motion:   ${seen} motions seen, not ${motions}")
endif()
if(bad)
    message(FATAL_ERROR "control_motion: the center does not come as it should:${bad}")
endif()
