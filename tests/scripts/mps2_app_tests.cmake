# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The tests in QEMU of what an application does: on the strip, in the launcher, over its pages. The
# firmware given out has none, so these are for one built with those of tests/apps
# (JANUS_TEST_APPS in tests/Kconfig). The others are in mps2_tests.cmake.

include(${CMAKE_CURRENT_LIST_DIR}/mps2_launcher.cmake)

# Each test on a flash file of its own, removed first, as in mps2_tests.cmake
set(launcher_cases contact home interrupt nested crown press rest)
if(CONFIG_JANUS_LAUNCHER_ICON_KB GREATER 0)
    list(APPEND launcher_cases cache)
endif()
if(CONFIG_JANUS_LAUNCHER_STANDBY)
    list(APPEND launcher_cases standby)
endif()
set(flash_files "")
foreach(t edge_back crown_pages page_close strip_language page_motion control_app launcher)
    set(${t}_flash ${CMAKE_BINARY_DIR}/qemu_${t}.flash.bin)
    list(APPEND flash_files ${${t}_flash})
endforeach()
foreach(scenario IN LISTS launcher_cases)
    list(APPEND flash_files ${CMAKE_BINARY_DIR}/qemu_launcher_${scenario}.flash.bin)
endforeach()
add_test(NAME qemu_flash_files_new COMMAND ${CMAKE_COMMAND} -E rm -f ${flash_files})
set_tests_properties(qemu_flash_files_new PROPERTIES FIXTURES_SETUP qemu_flash_files)

# Every point the page sends reaches LVGL, the one a finger went down at too, and on the screen;
# the drag says where it started and who took it (CONFIG_JANUS_GESTURE_LOG), among the lines
# the board prints of what the page sent
add_test(NAME qemu_edge_back
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/edge_back.bridge
                 --flash ${edge_back_flash} ${fw})
set_tests_properties(qemu_edge_back PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION
        "opened\nlayers: root app\n.*\n[^\n]*layer: drag right from 20,250, edge left: app takes it: back\n([^\n]*screen: [^\n]*\n)*[^\n]*gesture: let go [0-9]+ px on at [0-9]+ px/s: goes all the way\ncase 1\nlayers: root\n.*bridge done"
    FAIL_REGULAR_EXPRESSION
        "which is (smaller than zero|greater than)|stopped answering|cannot|ZEPHYR FATAL ERROR|bridge: QEMU exited")

# A turn from the face is left, as the face has no crown target; four swipes bring hello3, whose
# home page takes one, to the middle; a tap on "next" opens its second page, a list the crown
# scrolls, with a shot before and after two steps of it; its pickers page, with a shot of the
# captions and one of the day as the target; a press leaves the app for the menu, whose turns on
# the launcher ask for the pulses the script checks
set(check_crown_pages "crown turn 1 4: root ignored\n.*root: face hello0 hello1 hello2 \\[hello3\\]\n.*crown turn 1 4: root taken\n.*crown turn 1 4: root taken\n.*pm: depth 1\n.*shot: crown_pages_before.png, [1-9][0-9]+ lit pixels\n.*crown turn 2 8: app taken\n.*shot: crown_pages_after.png, [1-9][0-9]+ lit pixels\n.*crown turn 40 80: app taken\n.*pm: depth 2\n.*shot: crown_pages_captions.png, [1-9][0-9]+ lit pixels\n.*crown turn 1 4: app taken\n.*shot: crown_pages_target.png, [1-9][0-9]+ lit pixels\n.*crown press: app taken\n.*layers: root launcher\n.*crown turn 0 2: launcher ignored\n.*crown turn 0 2: launcher taken\n.*crown turn -9 -36: launcher taken\n.*crown turn -1 -4: launcher taken\n.*crown turn 1 4: launcher taken\n.*crown pages done")
set(crown_pages_fail
    "unknown command|bad arguments|cannot|does not build|did not come|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")
# The script checks the same patterns, and the pulses of the launcher's turns
add_test(NAME qemu_crown_pages
         COMMAND ${CMAKE_COMMAND} -DBRIDGE=${bridge} -DFIRMWARE=${fw}
                 -DFLASH=${crown_pages_flash} -DSCRIPT=${janus_root}/tests/scripts/crown_pages.bridge
                 -DCHECK=${check_crown_pages} -DFAIL=${crown_pages_fail}
                 -P ${janus_root}/tests/scripts/crown_pages.cmake)
set_tests_properties(qemu_crown_pages PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 90)

# hello3's second page closed by its back button, close="true", with the edge swipe's slide, which
# leaves the root's layer alone on top; then a system notice over the home page, saved as a shot
# with the GUI's clock held, which goes by itself once the clock runs on
add_test(NAME qemu_page_close
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/page_close.bridge
                 --flash ${page_close_flash} ${fw})
set_tests_properties(qemu_page_close PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION
        "root: face hello0 hello1 hello2 \\[hello3\\]\n.*pm: depth 1\n.*page close 1 back\n.*pm: close S:apps/hello3/second.xml\n.*layers: root\n.*pm: depth 0\n.*page close 2 notice\n.*notice: @settings.title\n.*clock held\n.*clock redrawn\n.*shot: page_close_notice.png, [1-9][0-9]+ lit pixels\n.*clock running\n.*notice: gone\n.*layers: root\n.*pm: depth 0\n.*page close done"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused|unavailable|close on a page above no other|did not come|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# Settings' pages, an app's page and the root strip follow a finger from its first px on, and slide
# at once for a tap, each as well as the others
add_test(NAME qemu_page_motion
         COMMAND ${CMAKE_COMMAND} -DBRIDGE=${bridge} -DFIRMWARE=${fw} -DFLASH=${page_motion_flash}
                 -DSCRIPT=${janus_root}/tests/scripts/page_motion.bridge
                 -P ${janus_root}/tests/scripts/page_motion.cmake)
set_tests_properties(qemu_page_motion PROPERTIES FIXTURES_REQUIRED qemu_flash_files TIMEOUT 120)

# The control center over hello0 and over its second page, which are as they were after each way back
set(center "wm: control center opens after [0-9]+ ms\n.*wm: control center closed\n.*")
set(check_app "hello0/main: count=2\n.*${center}${center}${center}hello0/main: count=2\n.*layers: root\n.*pm: depth 0\n.*")
string(APPEND check_app "control app second\n.*side press: app taken\n.*${center}${center}${center}layers: root app\n.*pm: depth 1\n.*hello0/main: count=2\n.*control app done")
add_test(NAME qemu_control_app
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/control_app.bridge
                 --flash ${control_app_flash} ${fw})
set_tests_properties(qemu_control_app PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files FIXTURES_SETUP control_app_frames
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_app}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|given up|does not build|did not come|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")
foreach(shot home second)
    add_test(NAME qemu_control_app_${shot}
             COMMAND ${CMAKE_COMMAND} -E compare_files
                     control_app_${shot}.png control_app_${shot}_back.png
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(qemu_control_app_${shot} PROPERTIES FIXTURES_REQUIRED control_app_frames)
endforeach()

# hello0's home page in another language, in the middle of the strip and beside the face: built
# again in Chinese and in English, and then drawn as it was after the start in English
set(strip_shot "[1-9][0-9]+ lit pixels\n.*")
set(strip_middle "root: slot 1 built again\n.*root: slot 2 built again\n.*")
set(check_strip "strip 1 english\n.*root: face \\[hello0\\] hello1 [^\n]*\n.*shot: strip_language_en.png, ${strip_shot}")
string(APPEND check_strip "strip 2 chinese\n.*${strip_middle}foreground: hello0\n.*shot: strip_language_zh.png, ${strip_shot}")
string(APPEND check_strip "strip 3 english\n.*${strip_middle}shot: strip_language_middle.png, ${strip_shot}")
string(APPEND check_strip "strip 4 beside\n.*${strip_middle}root: slot 1 built again\n.*root: face \\[hello0\\] hello1 [^\n]*\n.*shot: strip_language_beside.png, ${strip_shot}strip done")
add_test(NAME qemu_strip_language
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/strip_language.bridge
                 --flash ${strip_language_flash} ${fw})
set_tests_properties(qemu_strip_language PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files FIXTURES_SETUP strip_language_frames
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_strip}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused|does not build|did not come|no glyph|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")
foreach(shot middle beside zh)
    add_test(NAME qemu_strip_language_${shot}
             COMMAND ${CMAKE_COMMAND} -E compare_files
                     strip_language_en.png strip_language_${shot}.png)
    set_tests_properties(qemu_strip_language_${shot} PROPERTIES
        FIXTURES_REQUIRED strip_language_frames)
endforeach()
# In Chinese its Latin letters are Noto Sans SC's, so the comparisons above can tell
set_tests_properties(qemu_strip_language_zh PROPERTIES WILL_FAIL TRUE)

add_test(NAME qemu_launcher
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/launcher.bridge --flash ${launcher_flash} ${fw})
set_tests_properties(qemu_launcher PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files TIMEOUT 60
    PASS_REGULAR_EXPRESSION "layers: root launcher\n.*hello0 not running.*layers: root launcher\n.*hello0 not running.*interrupt at -([1-9]|[1-7][0-9]|8[0-7]) 0.*grid 0 0 zoom 220 preview 0.*layers: root launcher\n.*hello0 not running.*foreground: hello0.*layers: root launcher\n.*grid -${pitch} 0 zoom 220.*grid -${pitch} 0 zoom 220 preview 0.*layers: root launcher\n.*layers: root\nroot: .face..*grid -${pitch} 0 zoom 220.*layers: root\nroot: .face..*grid 0 0 zoom 220 preview 0.*grid -${pitch} 0 zoom 220 preview 0.*preview [1-9][0-9]+.*foreground: hello0.*launcher done"
    FAIL_REGULAR_EXPRESSION "cannot|does not build|<err> gui:|<err> wm:|ZEPHYR FATAL ERROR|bridge: QEMU exited")

set(check_home "foreground: hello1.*layers: root\nroot: .face..*layers: root launcher\n.*layers: root\nroot: .face..*layers: root launcher launched.*foreground: hello0.*crown press: launched taken\n.*layers: root launcher\n.*center done")
set(check_cache "icons used [1-9][0-9]* peak [1-9][0-9]* entries [1-9].*icons used [1-9].*hits [1-9].*icons used 0 peak [1-9][0-9]* entries 0.*cache done")
# A picture of the screen, two bytes a pixel
math(EXPR screen_bytes "${screen_w} * ${screen_h} * 2")
set(check_standby "standby built 1 hits 0 missed 0 bytes ${screen_bytes}.*standby built 1 hits 1 missed 0.*standby built 1 hits 1 missed 0.*standby built 1 hits 2 missed 0.*standby built 1 hits 2 missed 0 bytes ${screen_bytes}.*standby built 1 hits 3 missed 0.*standby built 1 hits 3 missed 1.*standby built 1 hits 3 missed 1 bytes 0.*standby built 1 hits 3 missed 2 bytes ${screen_bytes}.*standby built 1 hits 3 missed 2 bytes 0.*standby built 2 hits 3 missed 2 bytes ${screen_bytes}.*standby built 2 hits 4 missed 2.*standby built 3 hits 4 missed 2 bytes ${screen_bytes}.*settings/locale_set: status=0\n.*standby built 3 hits 4 missed 2 bytes 0.*standby built 3 hits 4 missed 3.*standby done")
set(check_contact "foreground: hello0.*layers: root launcher\n.*layers: root\nroot: .face..*foreground: hello0.*layers: root launcher\n.*layers: root\nroot: .face..*foreground: hello0.*layers: root launcher\n.*layers: root\nroot: .face..*foreground: hello0.*layers: root app\n.*contact done")
# A pixel of the clock's icon beside the middle, which the face covers
math(EXPR hand_x "${screen_w} / 2 - 10")
math(EXPR hand_y "${screen_h} / 2 + 15")
set(check_interrupt "foreground: hello1.*clock held\n.*crown turn 12 48: launcher taken\n.*dial reversed at [0-9]+\n.*clock stepped 160\ngrid 0 0 zoom 22[0-9] preview 0\npixel ${hand_x} ${hand_y}: [0-9A-E][0-9A-F]+\n.*shot: launcher_interrupt_face_offscreen.png, [1-9][0-9]+ lit pixels.*clock redrawn\n.*clock stepped 40\ngrid 0 0 zoom 22[0-9] preview 0\npixel ${hand_x} ${hand_y}: F[0-9A-F]+\n.*clock running\n.*clock running at [2-9][0-9][0-9]\n.*grid 0 0 zoom 220.*layers: root launcher\n.*layers: root\nroot: .face..*grid 22 0 zoom 220.*zoom 226.*zoom 233.*zoom 239.*zoom 246.*zoom 220.*layers: root launcher\n.*layers: root\nroot: .face..*grid 0 0 zoom 220.*layers: root launcher\n.*grid -${pitch} 0 zoom 220.*layers: root launcher\n.*foreground: hello0.*grid -${pitch} 0 zoom 220.*layers: root launcher\n.*layers: root\nroot: .face..*interrupt done")
set(check_press "crown turn 0 1: launcher ignored\ncrown press: launcher taken\ncrown turn 0 1: (launcher|root) ignored\n.*layers: root\nroot: .face..*press one\n.*grid -${pitch} 0 zoom 220.*crown turn 0 -1: launcher ignored\ncrown press: launcher taken\ncrown turn 0 5: launcher ignored\ncrown up\ncrown turn 0 1: launcher ignored\ncrown turn 0 -1: (launcher|root) ignored\n.*layers: root\nroot: .face..*press two\n.*layers: root\nroot: .face..*grid 0 0 zoom 220.*layers: root\nroot: .face..*press done")
set(check_nested "layers: root launcher launched power\n.*pm: depth 0.*layers: root launcher launched\n.*pm: depth 0.*layers: root launcher launched app\n.*pm: depth 1.*layers: root launcher launched app power.*foreground: hello0.*pm: depth 1\n.*crown turn -2 -8: power ignored\n.*crown press: power taken\n.*layers: root launcher launched app\n.*pm: depth 1\n.*crown press: app taken\n.*crown press: app taken\n.*shot: launcher_nested_resumed.png, [1-9][0-9]+ lit pixels\n.*layers: root launcher launched app\n.*pm: depth 1\n.*crown press: app taken\n.*layers: root launcher\n.*pm: depth 0\n.*crown press: launcher taken\n.*layers: root\n.*pm: depth 0\n.*nested done")
set(check_crown "crown turn 3 12: root ignored\ncrown press: root taken\n.*preview [1-9][0-9]+.*zoom 220 preview 0.*preview [1-9][0-9]+.*layers: root launcher\n.*zoom 220 preview 0.*layers: root launcher\n.*preview [1-9][0-9]+.*layers: root launcher\n.*preview [1-9][0-9]+.*layers: root launcher launched.*foreground: hello0.*crown turn -1 -4: launched ignored\ncrown press: launched taken\n.*layers: root launcher\n.*layers: root launcher launched.*foreground: hello0.*layers: root\nroot: .face..*detents done")
# A grid that is panned: it goes as far as the finger, and stays there
math(EXPR left_x "(${pitch} * 128 + 128) / 256 + 60")
math(EXPR left_y "(${pitch} * 222 + 128) / 256 + 6")
rest_check(check_rest hello0 hello1 "-${left_x} -${left_y}" "-${left_x} -${left_y}")

launcher_tests(${launcher_cases})

compare_grid(cache uncached cached)
compare_grid(standby initial restored)
compare_grid(standby cold after_wake)
compare_grid(nested detail resumed)
compare_grid(interrupt face_offscreen face_redrawn)
compare_rest()
