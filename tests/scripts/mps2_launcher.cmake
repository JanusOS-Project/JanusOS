# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# How the launcher's scripts are run, for the tests of the firmware given out (mps2_tests.cmake) and
# of the one with the tests' applications (mps2_app_tests.cmake).

# How far the grid goes from one icon to the next at rest: 220/1024 of the width
math(EXPR pitch "(${screen_w} * 220 + 512) / 1024")

# rest_check(<variable> <first> <second> <pulled> <left>)
#
# What launcher_rest.bridge prints, for check_rest: the names of the applications at the right of the
# watch face and below that one, and the grid's place, as "x launcher viewport" has it, under the
# finger that pulls it and after that has let go. An empty <left> is the place it was pulled from.
function(rest_check variable first second pulled left)
    set(lit "[1-9][0-9]+ lit pixels\n.*")
    set(rests " zoom 220 preview 0\n.*")
    set(root "layers: root\nroot: .face..*")
    set(home "grid 0 0${rests}")
    set(at_first "grid -${pitch} 0${rests}")
    # Half an icon to the right and 222/256 of one down
    math(EXPR right "(${pitch} * 128 + 128) / 256")
    math(EXPR down "(${pitch} * 222 + 128) / 256")
    set(at_second "grid -${right} -${down}${rests}")
    if(left STREQUAL "")
        set(left "-${right} -${down}")
    endif()
    set(launch "crown press: launcher taken\n.*")
    set(leave "crown press: launched taken\n.*")
    set(on "grid -[1-9][0-9]* -?[0-9]+ ")
    set(check "${home}shot: launcher_rest_home.png, ${lit}")
    string(APPEND check "rest 1 rim\n.*foreground: ${first}\n.*${leave}clock stepped 220\n${at_first}shot: launcher_rest_closed.png, ${lit}${at_first}layers: root launcher\n.*shot: launcher_rest_left.png, ${lit}")
    string(APPEND check "rest 2 middle\n.*foreground: ${first}\n.*${leave}${at_first}shot: launcher_rest_again.png, ${lit}")
    string(APPEND check "rest 3 second\n.*foreground: ${second}\n.*${leave}${at_second}shot: launcher_rest_second.png, ${lit}")
    string(APPEND check "rest 4 turn\n.*${on}zoom 1[0-9]+ preview 0\n.*${at_second}${on}zoom [23][0-9]+ preview [1-9][0-9]*\n.*${at_second}shot: launcher_rest_turned.png, ${lit}")
    string(APPEND check "rest 5 open\n.*foreground: ${second}\n.*${leave}${at_second}")
    string(APPEND check "rest 6 pull\n.*grid ${pulled}${rests}grid ${left}${rests}shot: launcher_rest_pulled.png, ${lit}")
    string(APPEND check "rest 7 face\n.*${launch}clock stepped 40\n${on}zoom 220 preview 0\n.*clock stepped 120\n${home}${root}crown press: root taken\n.*${home}shot: launcher_rest_reopened.png, ${lit}")
    string(APPEND check "rest 8 back\n.*${leave}${launch}clock stepped 40\n${launch}clock stepped 400\n${at_first}${launch}clock stepped 50\n${launch}clock stepped 30\n${on}zoom 220 preview 0\n.*${launch}${root}")
    string(APPEND check "rest 9 tap\n.*${leave}${root}${home}shot: launcher_rest_last.png, ${lit}rest done")
    set(${variable} "${check}" PARENT_SCOPE)
endfunction()

# launcher_tests(<scenario>...)
#
# A test qemu_launcher_<scenario> for tests/scripts/launcher_<scenario>.bridge, whose output is to
# match check_<scenario>, a variable of the caller. Each script owns its flash image, which the
# caller has removed first (qemu_flash_files), and its screenshot names.
function(launcher_tests)
    foreach(scenario IN LISTS ARGN)
        set(name launcher_${scenario})
        add_test(NAME qemu_${name} COMMAND ${bridge}
                 --script ${janus_root}/tests/scripts/${name}.bridge
                 --flash ${CMAKE_BINARY_DIR}/qemu_${name}.flash.bin ${fw})
        set_tests_properties(qemu_${name} PROPERTIES TIMEOUT 60
            FIXTURES_REQUIRED qemu_flash_files FIXTURES_SETUP ${name}_frames
            PASS_REGULAR_EXPRESSION "${check_${scenario}}"
            FAIL_REGULAR_EXPRESSION "unknown command|bad arguments|cannot|does not build|did not come|did not settle|bridge: QEMU exited|ZEPHYR FATAL ERROR")
    endforeach()
endfunction()

# compare_grid(<scenario> <first> <second>)
#
# Two shots of a scenario of launcher_cases, a variable of the caller, are the same picture. A
# comparison requires the run that produced both frames, including for filtered CTest runs.
function(compare_grid scenario first second)
    if(scenario IN_LIST launcher_cases)
        add_test(NAME qemu_launcher_${scenario}_${second}
                 COMMAND ${CMAKE_COMMAND} -E compare_files
                         launcher_${scenario}_${first}.png launcher_${scenario}_${second}.png)
        set_tests_properties(qemu_launcher_${scenario}_${second} PROPERTIES
                             FIXTURES_REQUIRED launcher_${scenario}_frames)
    endif()
endfunction()

# The shots of launcher_rest.bridge: the grid right after a page has closed is the one that stays,
# the same after the next time, and after a turn that is taken back; and from the watch face the
# launcher opens as the first time
function(compare_rest)
    compare_grid(rest closed left)
    compare_grid(rest left again)
    compare_grid(rest second turned)
    compare_grid(rest home reopened)
    compare_grid(rest home last)
endfunction()
