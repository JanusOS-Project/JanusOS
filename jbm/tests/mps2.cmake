# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JBM's tests on mps2/an521/cpu0/janus, in QEMU, added to the build's ctest.

# ---- Tests: ctest --test-dir <build directory> ----
set(jbm_scripts ${CMAKE_CURRENT_LIST_DIR})
set(jbm_flashes "")
foreach(t full sparse backup bench ram ram_refused unknown plus pick battery stop_abort wait_gone menu_shot rest keys client client_keys page
          charger_unknown charger_known charger_ultra3 off_unknown off_known off_ultra3 ultra3
          unserved charger_unserved off_unserved touch touch_broken touch_no_panel)
    set(${t}_flash ${CMAKE_BINARY_DIR}/jbm_q_${t}.bin)
    list(APPEND jbm_flashes ${${t}_flash})
endforeach()
add_test(NAME jbm_q_flash_files_new COMMAND ${CMAKE_COMMAND} -E rm -f ${jbm_flashes})
set_tests_properties(jbm_q_flash_files_new PROPERTIES FIXTURES_SETUP jbm_q_flash_files)

set(jbm_fail "unknown command|refused to change|jbm: stopped|cannot|did not come|ZEPHYR FATAL ERROR")

function(jbm_q_test name script flash pass)
    cmake_parse_arguments(ARG "" "AFTER;SETUP;FAIL" "" ${ARGN})
    add_test(NAME ${name}
             COMMAND ${bridge} --no-sys --script ${jbm_scripts}/${script} --flash ${flash} ${fw})
    set(fail "${jbm_fail}")
    if(ARG_FAIL)
        set(fail "${fail}|${ARG_FAIL}")
    endif()
    set_tests_properties(${name} PROPERTIES
        TIMEOUT 120
        FIXTURES_REQUIRED "jbm_q_flash_files;${ARG_AFTER}"
        PASS_REGULAR_EXPRESSION "${pass}"
        FAIL_REGULAR_EXPRESSION "${fail}")
    if(ARG_SETUP)
        set_tests_properties(${name} PROPERTIES FIXTURES_SETUP ${ARG_SETUP})
    endif()
endfunction()

jbm_q_test(jbm_q_full full.bridge ${full_flash}
    "jbm: record: A empty, B empty, 0 fails of none\n.*jbm: answered 7\n.*jbm: preparing, slot A\n.*jbm: receiving image 0, 5000 bytes, into code-a\n.*jbm: JanusOS is in, slot A, 5000 bytes and /sys 3000 bytes\n.*jbm: touch panel off\n[^\n]*boot: trial janus A\n.*bridge: QEMU exited, status 77"
    SETUP jbm_q_full)
jbm_q_test(jbm_q_tried tried.bridge ${full_flash}
    "jbm: record: A verified, B empty, 0 fails of none\n.*jbm: checking JanusOS A again\n[^\n]*jbm: silent, starting JanusOS\n[^\n]*jbm: starting JanusOS A, try 1 of 3\n[^\n]*boot: trial janus A\n.*bridge: QEMU exited, status 77"
    AFTER jbm_q_full FAIL "jbm: display on|jbm: touch panel|ft3168:")
jbm_q_test(jbm_q_backup backup.bridge ${backup_flash}
    "link: dropped at page 20000\n.*jbm: the link is lost: the backup ends at [0-9]+ pages\n[^\n]*jbm: backup failed \\(-104\\)\n.*screen: menu .*link: backup from page 0 of 65536\n.*jbm: backup done\n.*jbm: preparing, slot A\n.*bridge done"
    FAIL "bridge: QEMU exited")

add_test(NAME jbm_q_menu_shot
         COMMAND ${bridge} --no-sys --shot ${CMAKE_BINARY_DIR}/jbm_menu.png
                 --flash ${menu_shot_flash} ${fw})
set_tests_properties(jbm_q_menu_shot PROPERTIES
    TIMEOUT 60
    FIXTURES_REQUIRED jbm_q_flash_files
    PASS_REGULAR_EXPRESSION "menu published.*shot: [^\n]*, [1-9][0-9]+ lit pixels"
    FAIL_REGULAR_EXPRESSION "${jbm_fail}|shot: no frame|bridge: QEMU exited")

# An update of the watch's own firmware puts JBM into its slot JBM does not run from, which
# is 0x360000 bytes on the ULTRA3, the smallest of all: the Cortex-M build is to fit it
set(jbm_slot 0x360000)
add_test(NAME jbm_q_fits
         COMMAND ${CMAKE_COMMAND} -DFILE=${CMAKE_BINARY_DIR}/zephyr/zephyr.bin -DMAX=${jbm_slot}
                 -P ${CMAKE_CURRENT_LIST_DIR}/fits.cmake)
set_tests_properties(jbm_q_fits PROPERTIES PASS_REGULAR_EXPRESSION "fits: [0-9]+ of [0-9]+ bytes")

if(CONFIG_JANUS_BENCH_SUPPLY)
    jbm_q_test(jbm_q_bench bench.bridge ${bench_flash}
        "built for a bench supply.*battery 30%, on the charger: refused, needs the charger and 50%.*JanusOS is in, slot A.*bridge: QEMU exited, status 77")
else()
    jbm_q_test(jbm_q_battery battery.bridge ${battery_flash}
        "battery 80%, off the charger: refused.*battery 40%, on the charger: refused.*preparing, slot A.*the charger unplugged.*JanusOS is in, slot A.*bridge: QEMU exited, status 77"
        FAIL "preparing.*preparing|receiving JanusOS failed")
endif()
jbm_q_test(jbm_q_stop_abort stop_abort.bridge ${stop_abort_flash}
    "sending stop-abort.*stopping the package.*receiver released.*menu published.*screen: menu.*going on with slot A.*JanusOS is in, slot A.*bridge: QEMU exited, status 77"
    FAIL "nothing more came in|did not all come in|receiving JanusOS failed")
jbm_q_test(jbm_q_wait_gone wait_gone.bridge ${wait_gone_flash}
    "waiting for JanusOS.*receiver released.*the web page went before JanusOS came.*menu published.*screen: menu.*bridge done"
    FAIL "bridge: QEMU exited")

jbm_q_test(jbm_q_rest rest.bridge ${rest_flash}
    "screen: menu.*the screen off.*screen: menu.*jbm: answered 7.*the screen on.*bridge done"
    FAIL "bridge: QEMU exited")

jbm_q_test(jbm_q_keys keys.bridge ${keys_flash}
    "keys 1 side\n.*the screen on\n.*shot: keys_side.png, [1-9][0-9]+ lit pixels\n.*the screen off\n.*shot: keys_dark.png, 0 lit pixels\n.*keys 2 crown\n.*the screen on\n.*the screen off\n.*keys 3 turn\n.*the screen on\n.*the screen off\n.*keys 4 both\n.*crown pressed\n.*down key pressed\n.*the screen on\n.*down key released\n.*crown released\n.*screen: menu.*bridge done"
    FAIL "unknown (key|line)|jbm: answered|bridge: QEMU exited")

# A client is let in by the user alone: not for being connected, not by its own answer, and by both
# keys only when they are held for a second, from after the question on
jbm_q_test(jbm_q_client client.bridge ${client_flash}
    "nobody has allowed.*waiting for the web page.*ask 1 refused\n.*vibrating.*client_ask 0% 482913\n.*answer 15: 2\n.*answer 15: 2\n.*answer 15: 2\n.*answer 16: 2\n.*client_ask 0% 482913\n.*the client is not allowed\n.*screen: checking.*ask 2 gone\n.*client_ask 0% 000077\n.*the client is not allowed\n.*screen: checking.*ask 3 not answered\n.*client_ask 0% 004829\n.*the client is not allowed\n.*no web page in 20 s.*ask 4 allowed\n.*the client is allowed\n.*menu published.*screen: menu.*bridge done"
    FAIL "waiting for the web page.*menu published.*ask 4 allowed|no web page in.*client_ask 0% 004829|the client is allowed.*ask 4 allowed|answer 1[56]: 0")
jbm_q_test(jbm_q_client_keys client_keys.bridge ${client_keys_flash}
    "keys 1 dark\n.*vibrating.*the screen on.*client_ask 0% 482913\n.*keys 2 short\n.*client_ask 0% 482913\n.*keys 3 long\n.*allowed on the watch\n[^\n]*vibrating[^\n]*\n[^\n]*the client is allowed\n.*screen: menu.*keys 4 held before\n.*client_ask 0% 004829\n.*client_ask 0% 004829\n.*the client is allowed\n.*screen: menu.*bridge done"
    FAIL "bridge: QEMU exited|the client is allowed.*keys 3 long|held before\n.*the client is allowed.*client_ask")

# The touch controller is started once the panel, which has its supply, is up, and before the model,
# seconds of a watch's flash, is looked for: never reset without its supply. A finger is taken where
# it is, on a dark screen only to light it
jbm_q_test(jbm_q_touch touch.bridge ${touch_flash}
    "jbm: display on\n[^\n]*jbm: touch panel on\n.*jbm: model .*screen: menu.*touch: [0-9]+ transfers, [1-9][0-9]* frames, 1 resets, 0 without its supply\n.*nobody has allowed.*touch 1 allow\n.*the client is allowed\n.*menu published.*touch 2 dark\n.*the screen on\n.*screen: menu.*touch 3 lit\n.*jbm: answered.*bridge done"
    FAIL "touch 2 dark.*answered.*touch 3 lit|ft3168: invalid scan")
# Without a finger on it: a controller that never answers, one that answers nonsense, and a bus held
# low, each warned of once; and no panel, so no touch controller either
set(broken_steps "")
foreach(fault silent garbage stuck)
    string(APPEND broken_steps ".*touch ${fault}\n.*jbm: touch panel on\n.*jbm: model .*ft3168: invalid scan "
           ".*the client is allowed\n.*menu published.*screen: menu.*touch: [1-9][0-9]* transfers, 0 frames, ")
endforeach()
jbm_q_test(jbm_q_touch_broken touch_broken.bridge ${touch_broken_flash}
    "${broken_steps}.*bridge done"
    FAIL "ready after.*ready after|invalid scan.*invalid scan.*invalid scan.*invalid scan|no web page in")
jbm_q_test(jbm_q_touch_no_panel touch_no_panel.bridge ${touch_no_panel_flash}
    "touch no-panel\n.*jbm: no screen \\(-19\\), going on without it\n[^\n]*jbm: no screen, the touch panel stays off\n.*no finger\n.*the client is allowed\n.*menu published.*touch: 0 transfers, 0 frames, 0 resets, 0 without its supply\n.*bridge done"
    FAIL "touch no-panel.*touch panel on|the client is allowed.*no finger")

# Every control the simulator's page has for JBM, used as a hand uses it (tests/scripts/sim_page.mjs);
# before its version 22, Node.js has to be told to have a WebSocket
add_test(NAME jbm_q_sim_page
         COMMAND node --experimental-websocket ${janus_root}/tests/scripts/sim_page.mjs
                 jbm ${bridge} ${page_flash} ${fw} --no-sys)
set_tests_properties(jbm_q_sim_page PROPERTIES
    TIMEOUT 120
    FIXTURES_REQUIRED jbm_q_flash_files
    PASS_REGULAR_EXPRESSION "sim_page: ok, [1-9][0-9]* controls of jbm")

# Initialize the emulated NAND through JBM before seeding the vendor tables.
# Check both copies after the transfer, even when it ends in a RAM handoff.
dt_prop(flash_block PATH ${flash_node} PROPERTY erase-block-size)
function(jbm_model_test name model offset script pass)
    set(flash ${${name}_flash})
    set(test jbm_q_${name})
    set(table ${CMAKE_BINARY_DIR}/ftab_vendor_${model})
    set(args ${CMAKE_COMMAND} -DPYTHON=${PYTHON_EXECUTABLE}
        -DSIMNAND=${janus_root}/tools/simnand.py -DFLASH=${flash}
        -DMAIN=${table}.bin -DBACKUP=${table}_backup.bin -DBLOCK=${flash_block})
    set(helper ${jbm_scripts}/vendor_ftab.cmake)
    jbm_q_test(${test}_init menu.bridge ${flash} "screen: menu.*bridge done"
               SETUP ${test}_init)
    if(offset)
        set(image ${CMAKE_BINARY_DIR}/vendor_${model}.bin)
        add_test(NAME ${test}_image COMMAND ${PYTHON_EXECUTABLE} -I
                 ${jbm_scripts}/vendor_image.py ${model} ${image})
        set_tests_properties(${test}_image PROPERTIES FIXTURES_SETUP ${test}_init)
        list(APPEND args -DIMAGE=${image} -DIMAGE_AT=${offset})
    endif()
    add_test(NAME ${test}_put COMMAND ${args} -DMODE=put -P ${helper})
    set_tests_properties(${test}_put PROPERTIES FIXTURES_REQUIRED ${test}_init
                         FIXTURES_SETUP ${test}_put)
    jbm_q_test(${test} ${script} ${flash} "${pass}" AFTER ${test}_put SETUP ${test} ${ARGN})
    add_test(NAME ${test}_kept COMMAND ${args} -DMODE=check -P ${helper})
    set_tests_properties(${test}_kept PROPERTIES FIXTURES_REQUIRED ${test})
endfunction()

jbm_model_test(unknown unknown 0 unknown.bridge
    "model unknown.*nothing is installed.*the package is refused.*screen: menu.*bridge done"
    FAIL "preparing|receiving image|boot: trial")
if(CONFIG_JBM_SERVES_PROMAX)
    jbm_model_test(plus promaxplus 0x680000 menu.bridge
        "model HK10 Pro Max[+].*id 6529, firmware 3[.]02, from slot B.*screen: menu.*bridge done")
    jbm_model_test(pick promax 0x660000 pick.bridge
        "model HK10 Pro Max:.*not hk10promax: refused.*screen: waiting.*sending pick-promax-good.*JanusOS is in, slot A.*bridge: QEMU exited, status 77")
endif()
if(CONFIG_JBM_SERVES_ULTRA3)
    jbm_model_test(ultra3 ultra3 0x620000 model.bridge
        "model HK10 ULTRA3: [^\n]*id 5657, firmware 2[.]03, from slot B.*link_info: [^\n]*model hk10ultra3,.*bridge done")
endif()
# A watch JBM knows by its name that this build does not serve, its screen another's: as one it does
# not know. In builds that serve one kind of watch only, as the watches' own do (tests/run.sh)
if(NOT CONFIG_JBM_SERVES_ULTRA3)
    set(unserved ultra3 0x620000)
    set(unserved_name "HK10 ULTRA3")
elseif(NOT CONFIG_JBM_SERVES_PROMAX)
    set(unserved promaxplus 0x680000)
    set(unserved_name "HK10 Pro Max[+]")
endif()
set(unserved_why "${unserved_name} needs a boot manager of its own[.]")
if(unserved)
    jbm_model_test(unserved ${unserved} unserved.bridge
        "model unknown: .*the charger is left as it was found: ${unserved_why}\n.*nothing is installed.*link_info: [^\n]*model unknown,.* why '${unserved_why}'\n.*the package is refused.*screen: menu.*bridge done"
        FAIL "preparing|receiving image|boot: trial")
endif()
# The charger: on a watch JBM does not know not one register written, from its start on, and nothing
# said of a current; on one it knows its limits, with 96 mA while the screen is dark and else 8 mA.
# The model is looked for once, with the screen on by then, and the regions are listed once: seconds
# on a watch, which its screen is not to wait for. This one not taken over yet, the charger is set up
# once the model is known, and has the current of the lit screen again after that
set(regs_found "charger: regs 9f ac 0f 91 a3 7a c0 37 [0-9a-f][0-9a-f] 00 e0 00, 0 writes\n")
set(regs_8ma "charger: regs af 07 00 f5 c8 1a 40 b6 [0-9a-f][0-9a-f] 40 e4 00, [1-9][0-9]* writes\n")
string(REPLACE "07 00" "07 0b" regs_96ma "${regs_8ma}")
set(charger_steps "charger 1 menu\n.*REGS_LIT.*charger_dark.png, 0 lit pixels\n.*charger 2 dark\n.*REGS_DARK")
string(APPEND charger_steps ".*charger_lit.png, [1-9][0-9]+ lit pixels\n.*charger 3 lit\n.*REGS_LIT")
string(APPEND charger_steps ".*unplugged.*plugged in.*refused.*screen: menu.*charger 4 after\n.*REGS_LIT.*bridge done")
string(REPLACE "REGS_LIT" "${regs_found}" charger_left "${charger_steps}")
string(REPLACE "REGS_DARK" "${regs_found}" charger_left "${charger_left}")
string(REPLACE "REGS_LIT" "${regs_8ma}" charger_set "${charger_steps}")
string(REPLACE "REGS_DARK" "${regs_96ma}" charger_set "${charger_set}")
set(charger_twice "jbm: NAND .*jbm: NAND |jbm: region ftab: .*jbm: region ftab: ")
string(APPEND charger_twice "|charger is left as it was found.*charger is left as it was found")
string(APPEND charger_twice "|charger: set up: .*charger: set up: |the charger is not set up")
jbm_model_test(charger_unknown unknown 0 charger.bridge
    "jbm: display on\n.*jbm: NAND .*jbm: model unknown: .*the charger is left as it was found: The vendor's firmware says nothing of the watch.*${charger_left}"
    FAIL "charge current|charger: set up|${charger_twice}")
if(CONFIG_JBM_SERVES_PROMAX)
    jbm_model_test(charger_known promaxplus 0x680000 charger.bridge
        "jbm: display on\n.*jbm: NAND .*jbm: model HK10 Pro Max[+].*charger: set up: .*jbm: charge current set to 8 mA, the screen on\n.*${charger_set}"
        FAIL "charger is left as it was found|charge current not set|${charger_twice}")
endif()
if(CONFIG_JBM_SERVES_ULTRA3)
    jbm_model_test(charger_ultra3 ultra3 0x620000 charger.bridge
        "jbm: display on\n.*jbm: NAND .*jbm: model HK10 ULTRA3: .*charger: set up: .*jbm: charge current set to 8 mA, the screen on\n.*${charger_set}"
        FAIL "charger is left as it was found|charge current not set|${charger_twice}")
endif()
if(unserved)
    jbm_model_test(charger_unserved ${unserved} charger.bridge
        "jbm: display on\n.*jbm: NAND .*jbm: model unknown: .*the charger is left as it was found: ${unserved_why}\n.*${charger_left}"
        FAIL "charge current|charger: set up|${charger_twice}")
endif()
# A watch JBM does not know might not turn on again: no "Power off" in its menu, Restart where it was,
# and powering off refused whoever asks (12: DFU_ERR_UNEXPECT_STATE), the question, the backup and the
# menu going on. One it knows is powered off by the same finger
set(off_note "power off refused: the watch might not turn on again\n")
set(off_page "the web page answers 10\n[^\n]*${off_note}[^\n]*answer 10: 12\n")
set(off_refused
    "off 1 menu\n.*${off_page}.* why 'Not powered off: this watch might not turn on again.'\n.*${off_page}[^\n]*${off_note}.*screen: menu.*off 2 question\n.*${off_page}.*screen: restore_ask.*off 3 backup\n.*backup offered\n.*${off_page}.*${off_page}.*screen: backing_up.*backup done\n.*screen: menu.*off 4 finger\n.*jbm: answered 9\n.*the watch restarts\n.*screen: menu.*bridge done")
set(off_refused_fail
    "answer 10: 0|answered 10|powering off|board: power off|backup stopped|bridge: QEMU exited")
set(off_done
    "screen: menu.*jbm: answered 10\n.*jbm: powering off\n.*board: power off\n.*bridge: QEMU exited, status 0")
jbm_model_test(off_unknown unknown 0 off_unknown.bridge "${off_refused}" FAIL "${off_refused_fail}")
if(unserved)
    jbm_model_test(off_unserved ${unserved} off_unknown.bridge "${off_refused}"
                   FAIL "${off_refused_fail}")
endif()
if(CONFIG_JBM_SERVES_PROMAX)
    jbm_model_test(off_known promaxplus 0x680000 off_known.bridge "${off_done}"
                   FAIL "power off refused|answered 9")
endif()
if(CONFIG_JBM_SERVES_ULTRA3)
    jbm_model_test(off_ultra3 ultra3 0x620000 off_known.bridge "${off_done}"
                   FAIL "power off refused|answered 9")
endif()
# A program into RAM on a watch JBM installs nothing on, off the charger with the battery empty; the
# web page is told that JBM takes one (DEVICE_INFO, bit 0 of its flags). In a build without it, refused
if(CONFIG_JBM_RAM_LOAD)
    jbm_model_test(ram unknown 0 ram.bridge
        "link_info: [^\n]*flags 0x[0-9a-f]*[13579bdf]\n.*the package is refused.*receiving a program, [0-9]+ bytes, into RAM.*a program is in RAM.*starting the program from RAM.*bridge: QEMU exited, status 77"
        FAIL "preparing, slot|receiving image")
else()
    jbm_model_test(ram_refused unknown 0 ram_refused.bridge
        "link_info: [^\n]*flags 0x[0-9a-f]*[02468ace]\n.*a program to load into RAM: not in this build, refused.*screen: menu.*bridge done"
        FAIL "receiving a program|boot: trial|bridge: QEMU exited")
endif()

# The backup table initially selects JBM. Cancel once, then restore and
# inspect the persisted boot selection in the simulated NAND file.
function(jbm_restore_test model slot vendor)
    set(name jbm_q_restore_${model}_${slot})
    set(flash ${CMAKE_BINARY_DIR}/${name}.bin)
    set(table ${CMAKE_BINARY_DIR}/ftab_vendor_${model})
    set(watch ${PYTHON_EXECUTABLE} -I ${jbm_scripts}/vendor_watch.py)
    set(nand ${janus_root}/tools/simnand.py ${flash} ${table}.bin)
    add_test(NAME ${name}_new COMMAND ${CMAKE_COMMAND} -E rm -f ${flash})
    set_tests_properties(${name}_new PROPERTIES FIXTURES_SETUP ${name}_new)
    jbm_q_test(${name}_init menu.bridge ${flash} "screen: menu.*bridge done"
               AFTER ${name}_new SETUP ${name}_init)
    add_test(NAME ${name}_put COMMAND ${watch} put ${nand} ${table}_backup.bin
             --jbm ${slot} --model ${model} --other good)
    set_tests_properties(${name}_put PROPERTIES FIXTURES_REQUIRED ${name}_init
                         FIXTURES_SETUP ${name}_put)
    jbm_q_test(${name} restore.bridge ${flash}
        "screen: restore_ask.*screen: menu.*screen: restore_ask.*the backup table runs slot ${slot}.*done, slot ${vendor} runs.*the watch restarts"
        AFTER ${name}_put SETUP ${name}
        FAIL "jbm_restore: refused|boot: trial|bridge: QEMU exited")
    add_test(NAME ${name}_boots COMMAND ${watch} boots ${nand})
    set_tests_properties(${name}_boots PROPERTIES FIXTURES_REQUIRED ${name}
        PASS_REGULAR_EXPRESSION "boots: vendor [(]slot ${vendor}[)], by the backup table")
endfunction()

foreach(model promax promaxplus ultra3)
    jbm_restore_test(${model} A B)
    jbm_restore_test(${model} B A)
endforeach()

# Replay the browser's sparse /sys package. Check the entire partition
# against the recording, including the pages that must stay erased.
dt_nodelabel(sys_node NODELABEL sys_partition)
dt_reg_addr(sys_off PATH ${sys_node})
dt_reg_size(sys_size PATH ${sys_node})
math(EXPR sys_size "${sys_size}")
jbm_q_test(jbm_q_sparse sparse.bridge ${sparse_flash}
    "/sys is ${sys_size} bytes.*pages of it sent.*JanusOS is in, slot A.*bridge: QEMU exited, status 77"
    SETUP jbm_q_sparse)
add_test(NAME jbm_q_sparse_pages COMMAND ${PYTHON_EXECUTABLE} -I
         ${janus_root}/tests/scripts/sys_sparse.py check --simnand ${janus_root}/tools/simnand.py
         --flash ${sparse_flash} --offset ${sys_off} --size ${sys_size}
         --form ${janus_root}/tests/dfu/rec/sys.form)
set_tests_properties(jbm_q_sparse_pages PROPERTIES FIXTURES_REQUIRED jbm_q_sparse)
