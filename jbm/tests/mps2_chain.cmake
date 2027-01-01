# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The tests of JBM's boot chain on mps2/an521/cpu0/janus, in the ctest of a JBM built to take the
# watch over (jbm/boards/mps2_chain.conf and .overlay): start after start on one flash file, as
# the watch's boot loader starts it (boot_chain.py, which has what each test asserts).
#
# Those of a JBM that hangs, or that crashes or hangs as soon as its start is counted, need one that
# does, another build of the same each:
#
#   west build -b mps2/an521/cpu0/janus -d build/jbm-stall jbm -- <the same> \
#       -DCONFIG_JBM_TEST_STALL=y
#   west build ... -DJBM_CHAIN_STALL_BUILD=build/jbm-stall
#
# and so with CONFIG_JBM_TEST_EARLY_FAULT=y for JBM_CHAIN_FAULT_BUILD, and
# CONFIG_JBM_TEST_EARLY_SPIN=y for JBM_CHAIN_SPIN_BUILD. Those of a JBM for another kind of watch
# (jbm/Kconfig.watches) need one with CONFIG_JBM_SERVES_PROMAX=n, JBM_CHAIN_UNSERVING_BUILD.

set(JBM_CHAIN_STALL_BUILD "" CACHE PATH
    "Build directory of the same JBM with CONFIG_JBM_TEST_STALL=y, for the tests of one that hangs")
set(JBM_CHAIN_FAULT_BUILD "" CACHE PATH
    "Build directory of the same JBM with CONFIG_JBM_TEST_EARLY_FAULT=y, for early_fault")
set(JBM_CHAIN_SPIN_BUILD "" CACHE PATH
    "Build directory of the same JBM with CONFIG_JBM_TEST_EARLY_SPIN=y, for early_spin")
set(JBM_CHAIN_UNSERVING_BUILD "" CACHE PATH
    "Build directory of the same JBM with CONFIG_JBM_SERVES_PROMAX=n, for one on another's watch")

# Such a build itself never comes up, and has nothing to test alone
if(CONFIG_JBM_TEST_STALL OR CONFIG_JBM_TEST_EARLY_FAULT OR CONFIG_JBM_TEST_EARLY_SPIN)
    message(STATUS "jbm chain: a JBM that does not come up, for another build's tests: none here")
    return()
endif()
# Nor are they for a JBM that serves one kind of watch: they have watches of both
if(NOT CONFIG_JBM_SERVES_PROMAX OR NOT CONFIG_JBM_SERVES_ULTRA3)
    message(STATUS "jbm chain: a JBM for one kind of watch, for another build's tests: none here")
    return()
endif()
dt_nodelabel(chain_state NODELABEL boot_state)
dt_nodelabel(chain_handoff NODELABEL boot_handoff)
if(NOT chain_state OR NOT chain_handoff)
    message(STATUS "jbm chain: no retained memory (jbm/boards/mps2_chain.overlay): no tests")
    return()
endif()

dt_nodelabel(chain_record NODELABEL boot_record_partition)
dt_reg_addr(chain_record_off PATH ${chain_record})
dt_nodelabel(chain_jbm_a NODELABEL jbm_a_partition)
dt_nodelabel(chain_jbm_b NODELABEL jbm_b_partition)
dt_reg_addr(chain_jbm_a_off PATH ${chain_jbm_a})
dt_reg_addr(chain_jbm_b_off PATH ${chain_jbm_b})
dt_reg_size(chain_jbm_size PATH ${chain_jbm_a})
set(chain_dir ${CMAKE_BINARY_DIR}/chain)
set(chain_taken ${chain_dir}/taken.bin)
# Those of a watch taken over, which a JBM from before 0.0.1 may have done too, its slots elsewhere
# (boot/layout.h): run on such a watch as well
set(chain_taken_tests self self_back self_twin self_cut_receive self_cut_trial back_cut
    torn_update torn_back self_wrong table_lost_a table_lost_b mend mend_torn main_lost
    janus_cut)
set(chain_tests given_back given_back_cut torn_vendor torn_menu torn_pages not_a_table no_page
    not_back no_table strange not_offered ram stay_not given_back_wrong
    given_back_wrong_menu_a given_back_wrong_menu_b off charger)
# A watch JBM installs nothing on, for its model or for its flash, and stays on
foreach(t wait client off ram cut restore)
    list(APPEND chain_tests stay_${t}_model stay_${t}_flash)
endforeach()
set(chain_args --bridge ${bridge} --program A=${fw} --program B=${fw} --record ${chain_record_off})
set(chain_slots --jbm-slots ${chain_jbm_a_off},${chain_jbm_b_off},${chain_jbm_size})
set(chain_old_slots --jbm-slots 0xa40000,0xc40000,${chain_jbm_size})
# The takeover cut, reset, or a block of it gone bad, wherever it writes: from each slot of each
# watch, a few of its writes a test, so that none takes long
set(chain_takes a b plus_a plus_b ultra3_a ultra3_b)
foreach(watch ${chain_takes})
    foreach(part cut_${watch} cut_${watch}_table cut_${watch}_last again_${watch}_1
                 again_${watch}_2 again_${watch}_3 reset_${watch} bad_${watch}
                 wrong_${watch})
        list(APPEND chain_tests take_${part})
    endforeach()
endforeach()
if(JBM_CHAIN_STALL_BUILD)
    list(APPEND chain_taken_tests trial_hangs hangs_later hangs_alone mend_hangs)
    list(APPEND chain_tests old_unknown)
    foreach(watch ${chain_takes})
        list(APPEND chain_tests take_hangs_${watch}_1 take_hangs_${watch}_2)
    endforeach()
    list(APPEND chain_args --stalled ${JBM_CHAIN_STALL_BUILD}/zephyr/zephyr.elf)
else()
    message(STATUS "jbm chain: no JBM_CHAIN_STALL_BUILD: no tests of a JBM that hangs")
endif()
if(JBM_CHAIN_UNSERVING_BUILD)
    list(APPEND chain_taken_tests trial_unserving)
    list(APPEND chain_tests unserving stay_wait_unserving)
    list(APPEND chain_args --unserving ${JBM_CHAIN_UNSERVING_BUILD}/zephyr/zephyr.elf)
else()
    message(STATUS "jbm chain: no JBM_CHAIN_UNSERVING_BUILD: no tests of a JBM for another watch")
endif()
foreach(end fault spin)
    string(TOUPPER JBM_CHAIN_${end}_BUILD build)
    if(${build})
        list(APPEND chain_tests early_${end})
        list(APPEND chain_args --early-${end} ${${build}}/zephyr/zephyr.elf)
    else()
        message(STATUS "jbm chain: no ${build}: no early_${end}")
    endif()
endforeach()

function(jbm_chain_test test name)
    add_test(NAME jbm_chain_${test}
             COMMAND ${PYTHON_EXECUTABLE} -I ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/boot_chain.py
                     ${chain_args} --tables ${CMAKE_BINARY_DIR} ${ARGN} ${name})
    # The limit is for a test that hangs. The longest takes 110 to 150 s, and on a busy
    # computer it has taken 299
    set_tests_properties(jbm_chain_${test} PROPERTIES
        TIMEOUT 900
        PASS_REGULAR_EXPRESSION "boot_chain: ${name} passed"
        FAIL_REGULAR_EXPRESSION "FAILED|Traceback")
endfunction()

# The watch taken over by JBM's own takeover, once, and each test on a copy of it
jbm_chain_test(take take ${chain_slots} --flash ${chain_taken})
set_tests_properties(jbm_chain_take PROPERTIES FIXTURES_SETUP jbm_chain_taken)
foreach(t ${chain_taken_tests} ${chain_tests})
    jbm_chain_test(${t} ${t} ${chain_slots} --flash ${chain_dir}/${t}.bin --from ${chain_taken})
    set_tests_properties(jbm_chain_${t} PROPERTIES FIXTURES_REQUIRED jbm_chain_taken)
endforeach()
# And one a JBM from before 0.0.1 took over, which slot A runs, or B: old_a_* and old_b_*
foreach(slot a b)
    set(old ${chain_dir}/taken_old_${slot}.bin)
    jbm_chain_test(take_old_${slot} take_old_${slot} ${chain_old_slots} --flash ${old}
                   --from ${chain_taken})
    set_tests_properties(jbm_chain_take_old_${slot} PROPERTIES
        FIXTURES_REQUIRED jbm_chain_taken FIXTURES_SETUP jbm_chain_old_${slot})
    foreach(t ${chain_taken_tests} old_kept)
        jbm_chain_test(old_${slot}_${t} ${t} ${chain_old_slots}
                       --flash ${chain_dir}/old_${slot}_${t}.bin --from ${old})
        set_tests_properties(jbm_chain_old_${slot}_${t} PROPERTIES
            FIXTURES_REQUIRED jbm_chain_old_${slot})
    endforeach()
endforeach()
