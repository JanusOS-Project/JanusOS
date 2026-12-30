# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# How the launcher's scripts are run, for the tests of the firmware given out (mps2_tests.cmake) and
# of the one with the tests' applications (mps2_app_tests.cmake).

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
