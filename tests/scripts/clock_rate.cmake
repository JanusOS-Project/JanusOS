# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Runs the mps2 firmware with clock_rate.bridge and checks that the two uptimes it prints are as
# far apart as the machine's times next to them, which come from a counter of 100 Hz: to one of
# its ticks and a millisecond. A board that counts its timer at another rate than the machine's
# shows up as that ratio (0.8 when the board took the machine's 20 MHz for 25 MHz).
#   cmake -DBRIDGE=... -DFIRMWARE=... -DFLASH=... -DSCRIPT=... -P clock_rate.cmake

execute_process(COMMAND ${BRIDGE} --script ${SCRIPT} --flash ${FLASH} ${FIRMWARE}
                OUTPUT_VARIABLE out ERROR_VARIABLE out RESULT_VARIABLE rc TIMEOUT 60)
string(REGEX MATCHALL "uptime: [0-9]+ ms\nmachine: [0-9]+ ms" pairs "${out}")
list(LENGTH pairs n)
if(NOT rc EQUAL 0 OR NOT n EQUAL 2)
    message(FATAL_ERROR "clock_rate: the bridge gave ${rc} and ${n} times:\n${out}")
endif()
string(REGEX MATCHALL "[0-9]+" times "${pairs}")
list(GET times 0 uptime_from)
list(GET times 1 machine_from)
list(GET times 2 uptime_to)
list(GET times 3 machine_to)
math(EXPR uptime "${uptime_to} - ${uptime_from}")
math(EXPR machine "${machine_to} - ${machine_from}")
math(EXPR off "${uptime} - ${machine}")
message("clock_rate: the board counted ${uptime} ms in ${machine} ms of the machine's")
if(uptime LESS 4000 OR off LESS -11 OR off GREATER 11)
    message(FATAL_ERROR "clock_rate: the board's clock is off")
endif()
