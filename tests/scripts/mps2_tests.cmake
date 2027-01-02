# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JanusOS's tests on mps2/an521/cpu0/janus, in QEMU, added to the build's ctest: those of the
# firmware as it is given out. What needs applications to open is in mps2_app_tests.cmake, for a
# build of its own.

include(${CMAKE_CURRENT_LIST_DIR}/mps2_launcher.cmake)

# Each test on a flash file of its own, removed first: the flash keeps /user from one run to the
# next, and no test finds what another, or its last run, left there
set(flash_files "")
if(CONFIG_JANUS_RESOURCE_EDITOR)
    set(resource_flash ${CMAKE_BINARY_DIR}/qemu_resources.flash.bin)
    list(APPEND flash_files ${resource_flash})
    set(resource_script ${CMAKE_BINARY_DIR}/resources.bridge)
    file(WRITE ${resource_script} "wait 300\nx resource_check\nwait 1500\n")
    add_test(NAME qemu_resources COMMAND ${bridge} --script ${resource_script}
             --flash ${resource_flash} ${fw})
    set_tests_properties(qemu_resources PROPERTIES FIXTURES_REQUIRED qemu_flash_files
                        TIMEOUT 60 PASS_REGULAR_EXPRESSION "resource check: 0")
endif()
set(launcher_cases settings pair rest)
if(CONFIG_JANUS_USAGE)
    list(APPEND flash_files ${CMAKE_BINARY_DIR}/qemu_usage.flash.bin)
endif()
foreach(t hello touch_burst user_kept face_full sys_broken face_pick_close
        face_pick_cancel lang_switch face_data clock_rate gui_clock host_clock
        nand_cut watchdog power_menu battery smoke charge_screen bad_face
        settings_about settings_press settings_datetime
        settings_time_set settings_automatic settings_language settings_language_phone
        phone_panels phone_music alerts control_center control_motion night targets sim_keys
        sim_page steps breathe breathe_among heart staging_full
        settings_daily settings_quiet control_quiet music heap_mark)
    set(${t}_flash ${CMAKE_BINARY_DIR}/qemu_${t}.flash.bin)
    list(APPEND flash_files ${${t}_flash})
endforeach()
foreach(scenario IN LISTS launcher_cases)
    list(APPEND flash_files ${CMAKE_BINARY_DIR}/qemu_launcher_${scenario}.flash.bin)
endforeach()
if(JANUS_RAM_IMAGE)
    set(ram_image_flash ${CMAKE_BINARY_DIR}/qemu_ram_image.flash.bin)
    set(ram_image_text_flash ${CMAKE_BINARY_DIR}/qemu_ram_image_text.flash.bin)
    list(APPEND flash_files ${ram_image_flash} ${ram_image_text_flash})
endif()
add_test(NAME qemu_flash_files_new COMMAND ${CMAKE_COMMAND} -E rm -f ${flash_files})
set_tests_properties(qemu_flash_files_new PROPERTIES FIXTURES_SETUP qemu_flash_files)

# From the start to the watch face no frame lights more than a face does, some 30000 of the 200000
# pixels inside the corners: the screen under the pages, bare until the face is read, is black
add_test(NAME qemu_hello
         COMMAND ${bridge} --shot ${CMAKE_BINARY_DIR}/qemu_hello.png --flash ${hello_flash} ${fw})
set_tests_properties(qemu_hello PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION
        "svc: ready at [0-9]+ ms\n.*gui: started at [0-9]+ ms\n.*threads: [^\n]*gui\\*.*bridge: at most [0-9]?[0-9]?[0-9]?[0-9]?[0-9] lit pixels in a frame\nshot: [^\n]*, [1-9][0-9]+ lit pixels"
    FAIL_REGULAR_EXPRESSION
        "shot: no frame|cannot|<err> gpio_keys:|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering")

# What the lists of Settings have, in two languages: the words of each row, 94 px from one to the next,
# and the first row at y
function(rows_at var x y)
    set(rows "")
    foreach(words IN LISTS ARGN)
        math(EXPR at "${y} + 22")
        string(APPEND rows "lv_label .${x},${at} [0-9]+x[0-9]+. [^\n]*.${words}.\n.*")
        math(EXPR y "${y} + 94")
    endforeach()
    set(${var} "${rows}" PARENT_SCOPE)
endfunction()
set(root_words Phone "Do Not Disturb" "Display & Brightness" Vibration Health General)
set(root_words_zh 手机 勿扰 显示与亮度 振动 健康 通用)
# The root as it opens, three detents on and at its end: six rows, and 40 px below them
math(EXPR root_end_y "${screen_h} - 594")
rows_at(root_rows 100 84 ${root_words})
rows_at(root_rows_zh 100 84 ${root_words_zh})
rows_at(root_turned 100 -84 ${root_words})
rows_at(root_turned_zh 100 -84 ${root_words_zh})
rows_at(root_end 100 ${root_end_y} ${root_words})
rows_at(general_rows 46 84 About "Date & Time" Language)
rows_at(general_rows_zh 46 84 关于 日期与时间 语言)
rows_at(health_rows 46 84 "Reminder to Get Up" "Heart Rate")
rows_at(health_rows_zh 46 84 久坐提醒 心率)
# The page, in front, by its title
function(titled var title)
    set(${var} "lv_label .54,30 [0-9]+x[0-9]+. .${title}.\n.*" PARENT_SCOPE)
endfunction()
titled(root_title Settings)
titled(root_title_zh 设置)
titled(general_title General)
titled(general_title_zh 通用)

# Settings' root, General and the About page over that: one request to measure the storage as
# Settings enters; the root's rows, General's, and About's values as the topics hold them, its
# storage in KB and MB; a detent as the crown moves its list, the scroll indicator the turn shows,
# and an edge past the end; About where it was after the screen's off and on, and in another language
# at once; back by the chevron, to General and to the root, by a swipe from the left edge, and by a
# crown press all the way to the launcher
set(about_shot "clock held\n.*clock redrawn\n.*shot: settings_@.png, [1-9][0-9]+ lit pixels\n.*clock running\n.*")
foreach(shot root_en root_turned_en general_en about_en about_indicator about_end about_woken about_zh
        general_zh root_zh root_back general_back)
    string(REPLACE "@" ${shot} shot_${shot} "${about_shot}")
endforeach()
# A row leaves 22 px on each side, and the list ends 90 px below the top of its last line
math(EXPR row_w "${screen_w} - 44")
math(EXPR list_end "${screen_h} - 90")
set(check_about "about 1 root\n.*layers: root launcher launched\n.*pm: depth 0\n.*${root_title}lv_obj .22,84 ${row_w}x84. clickable\n +lv_label .38,102 48x48. [^\n]*\n +${root_rows}system/storage_refresh command count=1 subs=0 provided\n.*${shot_root_en}")
string(APPEND check_about "about 2 general\n.*crown turn 3 12: launched taken\n.*${shot_root_turned_en}layers: root launcher launched app\n.*pm: depth 1\n.*${general_title}lv_obj .22,84 ${row_w}x84. clickable\n +${general_rows}${shot_general_en}")
string(APPEND check_about "about 2 opened\n.*layers: root launcher launched app\n.*pm: depth 2\n.*system/device: version=([^ \n]+) model=QEMU MPS2-AN521 serial=[^\n]*\n.*system/storage: state=1 total_kib=79232 used_kib=512 [^\n]*\n.*lv_label .54,30 [0-9]+x[0-9]+. .About.\n.*.Janus Watch.\n.*.JanusOS Version.\n.*.QEMU MPS2-AN521.\n.*.Serial Number.\n.*offscreen .512 KB / 77.4 MB.\n.*${shot_about_en}")
# A pulse's line comes before or after the console's for its turn, which the script waits for
string(APPEND check_about "about 3 end\n.*svc_haptics: play detent\n.*${shot_about_indicator}about 3 past\n.*svc_haptics: play edge\n.*lv_label .46,[0-9]+ [0-9]+x[0-9]+. .512 KB / 77.4 MB.\n.*${shot_about_end}")
string(APPEND check_about "about 4 dark\n.*the screen off\n.*the screen on\n.*pm: depth 2\n.*${shot_about_woken}")
string(APPEND check_about "about 5 language\n.*settings/locale_set: status=0\n.*pm: depth 2\n.*.关于.\n.*.名称.\n.*.JanusOS 版本.\n.*.型号.\n.*.序列号.\n.*.存储空间.\n.*lv_label .46,${list_end} [0-9]+x[0-9]+. .512 KB / 77.4 MB.\n.*${shot_about_zh}")
string(APPEND check_about "about 6 back\n.*pm: close S:system/preferences/about.xml\n.*layers: root launcher launched app\n.*pm: depth 1\n.*${general_title_zh}${general_rows_zh}${shot_general_zh}pm: close S:system/preferences/general.xml\n.*layers: root launcher launched\n.*pm: depth 0\n.*${shot_root_zh}settings/locale_set: status=0\n.*${shot_root_back}")
string(APPEND check_about "about 7 swipe\n.*pm: depth 1\n.*${shot_general_back}pm: depth 2\n.*layer: drag right from 20,250, edge left: app takes it: back\n.*layers: root launcher launched app\n.*pm: depth 1\n.*")
string(APPEND check_about "about 8 press\n.*pm: depth 2\n.*crown press: app taken\n.*layers: root launcher\n.*foreground: none\n.*pm: depth 0\n.*about done")
add_test(NAME qemu_settings_about
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/settings_about.bridge
                 --flash ${settings_about_flash} ${fw})
set_tests_properties(qemu_settings_about PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files FIXTURES_SETUP settings_about_frames
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_about}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused|not sent|does not build|did not come|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")
# About is drawn the same after the screen has been off; the root once the two pages over it have gone,
# where the crown had left it; and General as it opens again
add_test(NAME qemu_settings_about_woken
         COMMAND ${CMAKE_COMMAND} -E compare_files settings_about_end.png settings_about_woken.png)
add_test(NAME qemu_settings_about_back
         COMMAND ${CMAKE_COMMAND} -E compare_files settings_root_turned_en.png
                 settings_root_back.png)
add_test(NAME qemu_settings_about_general
         COMMAND ${CMAKE_COMMAND} -E compare_files settings_general_en.png
                 settings_general_back.png)
set_tests_properties(qemu_settings_about_woken qemu_settings_about_back
                     qemu_settings_about_general PROPERTIES
    FIXTURES_REQUIRED settings_about_frames)

# The contacts a finger makes as it presses the crown, on About's list: none is taken, whether it
# comes before the press, with the key down or after it, and the press leaves for the launcher, at
# its size. One alone moves the list by the 14 px it is worth, once it has waited for a press
set(name_at ".*lv_label .46,@ [0-9]+x[0-9]+. .Name.\n.*")
string(REPLACE "@" 44 name_rests "${name_at}")
string(REPLACE "@" 30 name_moved "${name_at}")
set(check_settings_press "crown turn 1 4: app taken\n.*press 1 alone\n.*shot: settings_press_rest.png, [1-9][0-9]+ lit pixels\n${name_rests}crown turn 0 1: app ignored\nclock stepped 60\nshot: settings_press_waiting.png, [1-9][0-9]+ lit pixels\nclock stepped 600\n${name_moved}crown turn 0 -1: app ignored\n.*shot: settings_press_returned.png, [1-9][0-9]+ lit pixels\n")
string(APPEND check_settings_press ".*press 2 finger\n.*crown turn 0 1: app ignored\n.*crown turn 0 1: app ignored\n.*shot: settings_press_before.png, [1-9][0-9]+ lit pixels\ncrown press: app taken\ncrown turn 0 3: [a-z]+ ignored\n.*crown turn 0 -9: [a-z]+ ignored\n.*crown up\ncrown turn 0 -1: [a-z]+ ignored\n.*crown turn 0 -1: [a-z]+ ignored\n.*shot: settings_press_finger.png, [1-9][0-9]+ lit pixels\nclock stepped 1100\ngrid -${pitch} 0 zoom 220 preview 0\nlayers: root launcher\n.*pm: depth 0\n")
string(APPEND check_settings_press ".*press 3 clean\n.*pm: depth 2\n.*crown press: app taken\n.*shot: settings_press_clean.png, [1-9][0-9]+ lit pixels\nclock stepped 1100\ngrid -${pitch} 0 zoom 220 preview 0\nlayers: root launcher\n.*pm: depth 0\n.*press done")
add_test(NAME qemu_settings_press
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/settings_press.bridge
                 --flash ${settings_press_flash} ${fw})
set_tests_properties(qemu_settings_press PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files FIXTURES_SETUP settings_press_frames
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_settings_press}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused|did not come|did not settle|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")
# The page as it was at rest, while a contact waits, after it has gone back, and as the press comes;
# and the launcher as after a press without a contact
foreach(frame waiting returned before)
    add_test(NAME qemu_settings_press_${frame}
             COMMAND ${CMAKE_COMMAND} -E compare_files
                     settings_press_rest.png settings_press_${frame}.png)
endforeach()
add_test(NAME qemu_settings_press_finger
         COMMAND ${CMAKE_COMMAND} -E compare_files
                 settings_press_clean.png settings_press_finger.png)
set_tests_properties(qemu_settings_press_waiting qemu_settings_press_returned
                     qemu_settings_press_before qemu_settings_press_finger PROPERTIES
    FIXTURES_REQUIRED settings_press_frames)

# Settings' Date & Time page and its two pages, without a phone: a row for the date and one for the
# time, over midnight too, and no switch; each page on the clock's time, the day or the hour chosen,
# until a turn changes a value; the day no later than the month's last once the month or the year
# changes; an edit the clock leaves alone; the clock set to an edit by Set; and the clock's time
# again after each other way out, by Cancel, the chevron, a swipe from the left edge and a crown press
foreach(shot datetime_general_en datetime_en date_en date_chosen date_clamped time_en time_chosen
        datetime_zh date_zh time_zh datetime_general_zh datetime_back
        automatic_en by_hand_en automatic_again automatic_zh by_hand_zh)
    string(REPLACE "@" ${shot} shot_${shot} "${about_shot}")
endforeach()
function(datetime_edit var year month days day hour minute)
    set(${var} "preferences/edit: year=${year} month=${month} max_day=${days} day=${day} hour=${hour} minute=${minute}\n.*" PARENT_SCOPE)
endfunction()
# The rows of the page, each a name and a value, from the first line on
function(datetime_rows var date day time minute)
    set(${var} "clickable\n +lv_label .46,106 [^\n]*. .${date}.\n[^\n]*\n[^\n]*. .${day}.\n[^\n]*\n[^\n]*\n +lv_label .46,200 [^\n]*. .${time}.\n[^\n]*\n[^\n]*. .${minute}.\n.*" PARENT_SCOPE)
endfunction()
# The fields' frames, by which the one the crown turns is known
math(EXPR day_x "${screen_w} / 2 + 133")
math(EXPR month_x "${screen_w} / 2 + 25")
math(EXPR hour_x "${screen_w} / 2 - 100")
math(EXPR minute_x "${screen_w} / 2 + 99")
datetime_edit(first 2026 12 31 17 10 29)
datetime_edit(first_later 2026 12 31 17 11 29)
datetime_edit(first_after 2026 12 31 18 10 29)
datetime_edit(january 2028 1 31 31 10 29)
datetime_edit(leap 2028 2 29 29 10 29)
datetime_edit(common 2029 2 28 28 10 29)
datetime_edit(july 2029 7 31 14 8 5)
datetime_edit(july_after 2029 7 31 15 8 5)
datetime_edit(july_evening 2029 7 31 15 21 5)
datetime_edit(july_night 2029 7 31 15 21 59)
datetime_rows(first_rows Date "Dec 17, 2026" Time "10:29 AM")
datetime_rows(eve_rows Date "Dec 31, 2026" Time "11:59 PM")
datetime_rows(new_year_rows Date "Jan 1, 2027" Time "12:00 AM")
datetime_rows(july_rows Date "Jul 15, 2029" Time "8:05 AM")
datetime_rows(zh_rows 日期 2026年12月17日 时间 上午10:29)
set(play "svc_haptics: play detent\n.*")
set(open_datetime "pm: depth 2\n.*")
set(open_edit "pm: depth 3\n.*")
set(close_date "pm: close S:system/preferences/date.xml\n.*${open_datetime}")
set(close_time "pm: close S:system/preferences/time.xml\n.*${open_datetime}")
set(is_set "notice: @settings.time_set\n.*")
set(check_datetime "datetime 1 opened\n.*${general_rows}${shot_datetime_general_en}${open_datetime}preferences/clock: mode=0 automatic=0\n.*.Date & Time.\n.*${first_rows}${shot_datetime_en}")
string(APPEND check_datetime "datetime 2 follows\n.*${eve_rows}${new_year_rows}")
string(APPEND check_datetime "datetime 3 date\n.*${open_edit}${first}.Date.\n.*.Tap a field, turn the crown.\n.*.2026.\n.*.Year.\n.*.12.\n.*.Month.\n.*.Cancel.\n.*.Set.\n.*pixel ${day_x} 163: 30D058\npixel ${month_x} 163: 181818\n.*${shot_date_en}${january}")
string(APPEND check_datetime "datetime 4 month\n.*pixel ${day_x} 163: 181818\npixel ${month_x} 163: 30D058\n.*${shot_date_chosen}${play}${leap}${shot_date_clamped}")
string(APPEND check_datetime "datetime 5 year\n.*${play}${common}datetime 6 kept\n.*time/set_local: status=0\n.*${common}")
string(APPEND check_datetime "datetime 7 cancel\n.*${close_date}${july}${open_edit}${july}")
string(APPEND check_datetime "datetime 8 set\n.*${play}${july_after}pm: close S:system/preferences/date.xml\n.*${is_set}${open_datetime}${july_after}time/clock: [^\n]* year=2029 month=7 day=15 weekday=0 hour=8 minute=5 [^\n]*\n.*${july_rows}")
string(APPEND check_datetime "datetime 9 time\n.*${open_edit}${july_after}.Time.\n.*.Tap a field, turn the crown.\n.*.05.\n.*.Min.\n.*pixel ${hour_x} 163: 30D058\npixel ${minute_x} 163: 181818\n.*${shot_time_en}${play}${july_evening}pixel ${hour_x} 163: 181818\npixel ${minute_x} 163: 30D058\n.*${play}${july_night}${shot_time_chosen}pm: close S:system/preferences/time.xml\n.*${is_set}${open_datetime}${july_night}time/clock: [^\n]* year=2029 month=7 day=15 weekday=0 hour=21 minute=59 [^\n]*\n.*")
string(APPEND check_datetime "datetime 10 chevron\n.*.日期与时间.\n.*${zh_rows}${shot_datetime_zh}${open_edit}${play}${first_after}.日期.\n.*.点选一格，转动表冠.\n.*.年.\n.*.月.\n.*.取消.\n.*.设定.\n.*${shot_date_zh}${close_date}${first}${open_edit}.时间.\n.*.点选一格，转动表冠.\n.*.分.\n.*.取消.\n.*.设定.\n.*${shot_time_zh}${close_time}pm: close S:system/preferences/datetime.xml\n.*pm: depth 1\n.*${shot_datetime_general_zh}")
string(APPEND check_datetime "datetime 11 swipe\n.*${open_edit}${play}${first_later}.*layer: drag right from 20,250, edge left: app takes it: back\n.*${open_datetime}${first}")
string(APPEND check_datetime "datetime 12 press\n.*${open_edit}${play}${first_later}crown press: app taken\n.*layers: root launcher\n.*pm: depth 0\n.*${open_datetime}${first}${shot_datetime_back}datetime done")
add_test(NAME qemu_settings_datetime
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/settings_datetime.bridge
                 --flash ${settings_datetime_flash} ${fw})
set_tests_properties(qemu_settings_datetime PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files FIXTURES_SETUP settings_datetime_frames
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_datetime}"
    FAIL_REGULAR_EXPRESSION
        "Set Automatically|自动对时|unknown command|bad arguments|cannot|refused|no memory|does not build|did not come|time_failed|play edge|no glyph|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")
# The page opened by another way at the same time of the clock, after everything in between
add_test(NAME qemu_settings_datetime_back
         COMMAND ${CMAKE_COMMAND} -E compare_files settings_datetime_en.png settings_datetime_back.png)
set_tests_properties(qemu_settings_datetime_back PROPERTIES
    FIXTURES_REQUIRED settings_datetime_frames)

# Set on Settings' pages for the date and for the time, each time with what the clock is after it:
# the last minute of a year, and the new year a minute on; February 29, late in the minute as the
# clock was; a day brought down to its month's last; a date in summer set in winter, with the offset
# of that date; and a clock left where it was, in the middle of a minute, by Cancel and by Set on an
# edit nobody changed. A second of these is as the script came to it, and has some room
foreach(shot en zh)
    string(REPLACE "@" time_set_${shot} shot_${shot} "${about_shot}")
endforeach()
function(clock_reads var epoch offset year month day weekday hour minute)
    set(${var} "time/clock: epoch=${epoch} utc_offset_min=${offset} year=${year} month=${month} day=${day} weekday=${weekday} hour=${hour} minute=${minute} [^\n]*\n.*" PARENT_SCOPE)
endfunction()
clock_reads(last_minute 1798761540 0 2026 12 31 4 23 59)
clock_reads(new_year 1798761600 0 2027 1 1 5 0 0)
clock_reads(leap_eve 1835346583 0 2028 2 28 1 10 29)
clock_reads(leap_day "18354329(8[5-9]|9[0-9])" 0 2028 2 29 2 10 29)
clock_reads(september "17907605[45][0-9]" 60 2026 9 30 3 10 29)
clock_reads(summer "17842805[45][0-9]" 60 2026 7 17 5 10 29)
clock_reads(half_past 1797503370 0 2026 12 17 4 10 29)
set(check_time_set "time set 1 new year\n.*${open_edit}${is_set}${shot_en}${open_datetime}${last_minute}${new_year}")
string(APPEND check_time_set "time set 2 leap day\n.*${leap_eve}${open_edit}${is_set}${open_datetime}${leap_day}")
string(APPEND check_time_set "time set 3 clamped\n.*${open_edit}${is_set}${open_datetime}${september}")
string(APPEND check_time_set "time set 4 summer\n.*${open_edit}${is_set}${shot_zh}${open_datetime}${summer}")
string(APPEND check_time_set "time set 5 cancel\n.*${half_past}${open_edit}hour=11 minute=29\n.*${close_time}${half_past}")
string(APPEND check_time_set "time set 6 unchanged\n.*${open_edit}hour=10 minute=29\n.*${close_time}${half_past}time set done")
add_test(NAME qemu_settings_time_set
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/settings_time_set.bridge
                 --flash ${settings_time_set_flash} ${fw})
set_tests_properties(qemu_settings_time_set PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 120
    PASS_REGULAR_EXPRESSION "${check_time_set}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused|no memory|does not build|did not come|time_failed|no glyph|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# The switch on Settings' Date & Time page, with the phone the board makes up: on, with nothing to
# set by hand; off by a tap on its row, the setting too; a time set by hand; on again by a tap on the
# switch; on from elsewhere, which closes the page a time is being set on and drops its edit; no
# switch once the phone is forgotten; and a phone that is away as good as one that is there
set(clock_none "preferences/clock: mode=0 automatic=0\n.*")
set(clock_by_hand "preferences/clock: mode=1 automatic=0\n.*")
set(clock_automatic "preferences/clock: mode=2 automatic=1\n.*")
set(set_on "settings/time: zone=[^ \n]+ automatic=1\n.*")
set(set_off "settings/time: zone=[^ \n]+ automatic=0\n.*")
# The switch is at the right of its row; the pixels are those its knob leaves, on and off
math(EXPR switch_x "${screen_w} - 118")
math(EXPR switch_on "${screen_w} - 110")
math(EXPR switch_off "${screen_w} - 54")
set(switch_row "lv_label .46,106 [^\n]*. .Set Automatically.\n +lv_switch .${switch_x},104 72x44.\n")
# The note is the last thing on the page: what follows these is the script's next line
set(phone_rows "${switch_row}[^\n]*. .Your phone sets the date and time..\n")
set(hand_rows "${switch_row}[^\n]*\n +lv_label .46,200 [^\n]*. .Date.\n.*.Dec 17, 2026.\n.*lv_label .46,294 [^\n]*. .Time.\n.*.10:29 AM.\n.*")
set(check_automatic "automatic 1 on\n.*${open_datetime}${clock_automatic}${set_on}${phone_rows}pixel ${switch_on} 126: 30D058\n.*${shot_automatic_en}")
string(APPEND check_automatic "automatic 2 off\n.*${clock_by_hand}${set_off}${hand_rows}pixel ${switch_off} 126: 383838\n.*${shot_by_hand_en}")
string(APPEND check_automatic "automatic 3 by hand\n.*${open_edit}${play}${first_later}pm: close S:system/preferences/time.xml\n.*${is_set}${open_datetime}time/clock: epoch=1797506940 [^\n]*\n.*${clock_automatic}${set_on}${phone_rows}${shot_automatic_again}")
string(APPEND check_automatic "automatic 4 taken\n.*${shot_automatic_zh}${clock_by_hand}${shot_by_hand_zh}${open_edit}${play}${first_later}${close_time}${clock_automatic}${first}")
string(APPEND check_automatic "automatic 5 forgotten\n.*${open_datetime}${clock_none}${set_on}${first_rows}")
string(APPEND check_automatic "automatic 6 away\n.*${clock_automatic}.*automatic done")
add_test(NAME qemu_settings_automatic
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/settings_automatic.bridge
                 --flash ${settings_automatic_flash} ${fw})
set_tests_properties(qemu_settings_automatic PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_automatic}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused|no memory|does not build|did not come|failed|no glyph|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# Settings' Language page without a phone: every language by its own name and the mark on the one in
# use; one the settings service refuses, in a notice, all else as it was; Chinese and English again
# by their rows, each text on the page in place; Chinese in General and the root, by the chevron, and
# in Settings opened again from the launcher; and English from a page built in Chinese
foreach(shot general_en en failed zh back general_zh root_zh launcher_zh again root_again launcher_en)
    string(REPLACE "@" language_${shot} shot_${shot} "${about_shot}")
endforeach()
set(names "lv_label .46,106 [0-9]+x[0-9]+. .English.\n.*lv_label .46,200 [0-9]+x[0-9]+. .简体中文.\n.*")
# The mark, at the right of a row
math(EXPR mark_x "${screen_w} - 64")
set(in_en "settings/locale: language=en [^\n]*\n.*pm: depth 2\n.*lv_label .54,30 [0-9]+x[0-9]+. .Language.\n.*${names}pixel ${mark_x} 125: 30D058\npixel ${mark_x} 219: 181818\n.*")
set(in_zh "settings/locale: language=zh [^\n]*\n.*pm: depth 2\n.*lv_label .54,30 [0-9]+x[0-9]+. .语言.\n.*${names}pixel ${mark_x} 125: 181818\npixel ${mark_x} 219: 30D058\n.*")
set(general_zh "${general_title_zh}${general_rows_zh}")
set(launcher "crown press: launched taken\n.*layers: root launcher\n.*foreground: none\n.*pm: depth 0\n.*")
set(check_language "language 1 opened\n.*${shot_general_en}${in_en}${shot_en}")
string(APPEND check_language "language 2 refused\n.*settings: language ZZ not set: -1\n.*notice: @settings.language_failed\n.*${shot_failed}notice: gone\n.*${in_en}")
string(APPEND check_language "language 2b missed\n.*layer: drag right from 30,220, edge none: nobody takes it[^\n]*\n.*${in_en}")
string(APPEND check_language "language 3 chinese\n.*${in_zh}${shot_zh}")
string(APPEND check_language "language 4 english\n.*${in_en}${shot_back}")
string(APPEND check_language "language 5 around\n.*pm: close S:system/preferences/language.xml\n.*${general_zh}${shot_general_zh}pm: close S:system/preferences/general.xml\n.*${root_title_zh}${root_turned_zh}${shot_root_zh}${launcher}${shot_launcher_zh}")
string(APPEND check_language "language 6 again\n.*${root_title_zh}${root_rows_zh}${general_zh}${in_en}${shot_again}")
string(APPEND check_language "pm: close S:system/preferences/language.xml\n.*${general_title}${general_rows}pm: close S:system/preferences/general.xml\n.*${root_title}${root_turned}${shot_root_again}${launcher}${shot_launcher_en}language done")
add_test(NAME qemu_settings_language
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/settings_language.bridge
                 --flash ${settings_language_flash} ${fw})
set_tests_properties(qemu_settings_language PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files FIXTURES_SETUP settings_language_frames
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_language}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused by|does not build|did not come|no glyph|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")
# The page in English is the same after Chinese in between
add_test(NAME qemu_settings_language_back
         COMMAND ${CMAKE_COMMAND} -E compare_files settings_language_en.png settings_language_back.png)
set_tests_properties(qemu_settings_language_back PROPERTIES
    FIXTURES_REQUIRED settings_language_frames)

# The same page with the phone the board makes up: its row first, and one mark, on that row while
# the language is the phone's, else on the language in use. English, in use already, by its row; the
# phone's again; Chinese from the phone; Chinese by its row; a phone that is forgotten, its row gone
# and the mark on Chinese; and one that is away, as good as one that is there
foreach(shot phone_en chosen_en phone_zh chosen_zh)
    string(REPLACE "@" language_${shot} shot_${shot} "${about_shot}")
endforeach()
function(own_language var mode code language automatic)
    set(${var} "preferences/language: mode=${mode} code=${code}\n.*settings/locale: language=${language} hour12=1 automatic=${automatic}\n.*pm: depth 2\n.*" PARENT_SCOPE)
endfunction()
own_language(of_phone_en 2 "" en 1)
own_language(chosen_en 1 en en 0)
own_language(of_phone_zh 2 "" zh 1)
own_language(chosen_zh 1 zh zh 0)
own_language(no_phone_zh 0 zh zh 1)
set(rows_en "lv_label .54,30 [^\n]*. .Language.\n.*lv_label .46,106 [^\n]*. .Same as Phone.\n.*lv_label .46,200 [^\n]*. .English.\n.*lv_label .46,294 [^\n]*. .简体中文.\n.*")
set(rows_zh "lv_label .54,30 [^\n]*. .语言.\n.*lv_label .46,106 [^\n]*. .跟随手机.\n.*lv_label .46,200 [^\n]*. .English.\n.*lv_label .46,294 [^\n]*. .简体中文.\n.*")
# The marks of the three rows, and what is at the third's place without the phone's: nothing
set(mark_first "pixel ${mark_x} 125: 30D058\npixel ${mark_x} 219: 181818\npixel ${mark_x} 313: 181818\n.*")
set(mark_second "pixel ${mark_x} 125: 181818\npixel ${mark_x} 219: 30D058\npixel ${mark_x} 313: 181818\n.*")
set(mark_third "pixel ${mark_x} 125: 181818\npixel ${mark_x} 219: 181818\npixel ${mark_x} 313: 30D058\n.*")
set(mark_last_of_two "pixel ${mark_x} 125: 181818\npixel ${mark_x} 219: 30D058\npixel ${mark_x} 313: 000000\n.*")
set(check_own "own 1 english\n.*${of_phone_en}${rows_en}${mark_first}${shot_phone_en}")
string(APPEND check_own "own 2 chosen\n.*${chosen_en}${rows_en}${mark_second}${shot_chosen_en}")
string(APPEND check_own "own 3 back\n.*${of_phone_en}${rows_en}${mark_first}")
string(APPEND check_own "own 4 chinese\n.*settings/locale_set: status=0\n.*${of_phone_zh}${rows_zh}${mark_first}${shot_phone_zh}")
string(APPEND check_own "own 5 chosen\n.*${chosen_zh}${rows_zh}${mark_third}${shot_chosen_zh}")
string(APPEND check_own "own 6 forgotten\n.*preferences/language: mode=2 code=\n.*${no_phone_zh}${names}${mark_last_of_two}")
string(APPEND check_own "own 7 away\n.*preferences/language: mode=2 code=\n.*own done")
add_test(NAME qemu_settings_language_phone
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/settings_language_phone.bridge
                 --flash ${settings_language_phone_flash} ${fw})
set_tests_properties(qemu_settings_language_phone PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_own}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused|no memory|does not build|did not come|failed|no glyph|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# The root to its end and the pages of its rows, and Health with its own: a value changed on each, in
# its setting as well, and the page in both languages. While vibration is off a turn of the list
# starts no pulse, which FAIL_REGULAR_EXPRESSION sees between two of the script's lines
foreach(shot root_end_en root_end_zh display_en display_zh timeout_en vibration_en vibration_zh
        health_en health_zh sit_en sit_zh interval_en daytime_en)
    string(REPLACE "@" ${shot} shot_${shot} "${about_shot}")
endforeach()
set(row "lv_label .46,[0-9]+ [0-9]+x[0-9]+. ")
set(check_daily "daily 1 root\n.*crown turn 7 28: launched taken\n.*svc_haptics: play edge\n.*${root_title}${root_end}${shot_root_end_en}")
string(APPEND check_daily "daily 2 display\n.*pm: depth 1\n.*lv_label .54,30 [0-9]+x[0-9]+. .Display.\n.*${row}.Brightness.\n.*. .60%.\n.*${row}.Screen Off.\n.*. .Default.\n.*${shot_display_en}crown turn 2 8: app taken\n.*settings/display: brightness=70 raise_to_wake=1 [^\n]*timeout_s=0\n.*settings/display: brightness=70 raise_to_wake=0 [^\n]*timeout_s=0\n.*pm: depth 2\n.*settings/display: brightness=70 raise_to_wake=0 [^\n]*timeout_s=30\n.*${shot_timeout_en}")
string(APPEND check_daily "pm: close S:system/preferences/timeout.xml\n.*. .70%.\n.*. .30 s.\n.*${shot_display_zh}pm: depth 0\n.*${shot_root_end_zh}")
string(APPEND check_daily "daily 3 vibration\n.*pm: depth 1\n.*settings/haptics: on=0\n.*${shot_vibration_zh}daily 3 still\n.*crown turn -2 -8: launched taken\n.*crown turn 3 12: launched taken\n.*daily 3 on again\n.*settings/haptics: on=1\n.*${shot_vibration_en}pm: depth 0\n.*")
string(APPEND check_daily "daily 4 health\n.*pm: depth 1\n.*lv_label .54,30 [0-9]+x[0-9]+. .Health.\n.*${health_rows}${shot_health_en}daily 4 sit\n.*pm: depth 2\n.*lv_label .54,30 [0-9]+x[0-9]+. .Get Up.\n.*${row}.After.\n.*. .60 min.\n.*${row}.From.\n.*. .9:00 AM.\n.*${row}.To.\n.*. .9:00 PM.\n.*${shot_sit_en}settings/sit: on=1 interval_min=60 from_min=540 to_min=1260\n.*settings/sit: on=0 interval_min=60 from_min=540 to_min=1260\n.*pm: depth 3\n.*settings/sit: on=0 interval_min=90 from_min=540 to_min=1260\n.*${shot_interval_en}")
string(APPEND check_daily "pm: depth 3\n.*crown turn -1 -4: app taken\n.*preferences/daytime: hour=20 minute=0 end=1 same=0\n.*${shot_daytime_en}pm: close S:system/preferences/daytime.xml\n.*pm: depth 2\n.*settings/sit: on=0 interval_min=90 from_min=540 to_min=1200\n.*. .90 min.\n.*. .8:00 PM.\n.*${shot_sit_zh}pm: close S:system/preferences/sit.xml\n.*pm: depth 1\n.*lv_label .54,30 [0-9]+x[0-9]+. .健康.\n.*${health_rows_zh}${shot_health_zh}daily done")
add_test(NAME qemu_settings_daily
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/settings_daily.bridge
                 --flash ${settings_daily_flash} ${fw})
set_tests_properties(qemu_settings_daily PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 120
    PASS_REGULAR_EXPRESSION "${check_daily}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused|no memory|does not build|did not come|failed|no glyph|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering|daily 3 still\n.*svc_haptics: play .*daily 3 on again")

# Do Not Disturb by its page, with the service: an hour from 21:30 and off again; the period, whose
# night takes the next hour over; its end on its beginning, which the page refuses, and an hour on;
# off before the night, which comes at 22:00 by itself; off in it, for this night alone; and until
# the period ends, which gives it back. What the service says is read after each, and the row
foreach(shot quiet_en quiet_for_en quiet_on_en quiet_period_en daytime_same_en daytime_same_zh
        quiet_on_zh quiet_later_zh quiet_period_zh)
    string(REPLACE "@" ${shot} shot_${shot} "${about_shot}")
endforeach()
# off, later and on, each with its day (1 today, 2 tomorrow) and minute
set(quiet_off "quiet/now: on=0 look=0 day=0 minute=0\n.*")
set(quiet_later "quiet/now: on=0 look=1 day=@ minute=1320\n.*")
string(REPLACE "@" 1 quiet_later_today "${quiet_later}")
string(REPLACE "@" 2 quiet_later_tomorrow "${quiet_later}")
set(quiet_to_eleven "quiet/now: on=1 look=2 day=1 minute=1380\n.*")
set(check_quiet "quiet 1 page\n.*pm: depth 1\n.*${quiet_off}lv_label .54,30 [0-9]+x[0-9]+. .Do Not Disturb.\n.*${row}.Do Not Disturb.\n.*${row}.Off.\n.*${row}.Every Day.\n.*. .22:00.\n.*. .7:00.\n.*${shot_quiet_en}")
string(APPEND check_quiet "quiet 2 hour\n.*pm: depth 2\n.*${row}.For 1 Hour.\n.*${row}.Until 22:30.\n.*${row}.Until Morning.\n.*${row}.Until 9:00 tomorrow.\n.*${row}.Always On.\n.*${row}.Until you turn it off.\n.*${shot_quiet_for_en}pm: close S:system/preferences/quiet_for.xml\n.*quiet/now: on=1 look=2 day=1 minute=1350\n.*${shot_quiet_on_en}${quiet_off}")
string(APPEND check_quiet "quiet 3 daily\n.*settings/quiet: automatic=1 from_min=1320 to_min=420\n.*${quiet_later_today}pm: depth 2\n.*${row}.For 1 Hour.\n.*${row}.Until 7:00 tomorrow.\n.*${row}.Until the Period Ends.\n.*${row}.Until 7:00 tomorrow.\n.*${shot_quiet_period_en}pm: close S:system/preferences/quiet_for.xml\n.*quiet/now: on=1 look=2 day=2 minute=420\n.*")
string(APPEND check_quiet "quiet 4 same\n.*crown turn -14 -56: app taken\n.*preferences/daytime: hour=22 minute=0 end=1 same=0\n.*preferences/daytime: hour=22 minute=0 end=1 same=1\n.*${shot_daytime_same_en}${shot_daytime_same_zh}crown turn 1 4: app taken\n.*preferences/daytime: hour=23 minute=0 end=1 same=0\n.*pm: close S:system/preferences/daytime.xml\n.*settings/quiet: automatic=1 from_min=1320 to_min=1380\n.*${quiet_to_eleven}${row}.到下午11:00.\n.*. .下午10:00.\n.*. .下午11:00.\n.*${shot_quiet_on_zh}")
string(APPEND check_quiet "quiet 5 night\n.*${quiet_later_today}time/set: status=0\n.*${quiet_to_eleven}${quiet_later_tomorrow}${shot_quiet_later_zh}")
string(APPEND check_quiet "quiet 6 period\n.*pm: depth 2\n.*${shot_quiet_period_zh}.*${quiet_to_eleven}quiet done")
add_test(NAME qemu_settings_quiet
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/settings_quiet.bridge
                 --flash ${settings_quiet_flash} ${fw})
set_tests_properties(qemu_settings_quiet PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 120
    PASS_REGULAR_EXPRESSION "${check_quiet}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused|no memory|does not build|did not come|failed|no glyph|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# What a phone brings to the screen, its topics set by hand (docs/architecture/system-surfaces.md)
set(ask_seen "phone panel pairing\n.*")
set(ask_gone "phone panel pairing closed\n.*")
set(ask_stays "side press: phone ignored\n.*")
set(check_phone "${ask_seen}layers: root phone\n.*${ask_stays}shot: ask_done_en.png[^\n]*\n.*${ask_gone}phone/link: state=3 .*")
string(APPEND check_phone "ask refused\n.*${ask_seen}${ask_gone}layers: root\n.*${ask_seen}${ask_gone}")
string(APPEND check_phone "ask not answered\n.*${ask_seen}${ask_gone}${ask_seen}${ask_gone}")
string(APPEND check_phone "ask in vain\n.*${ask_seen}${ask_stays}${ask_gone}notice: @phone.pair_failed\n.*layers: root\n")
string(APPEND check_phone ".*phone panel locate\n.*${ask_stays}phone panel locate closed\n.*phone panel pairing\n")
string(APPEND check_phone ".*phone panel locate\n.*phone panel locate closed\n")
string(APPEND check_phone ".*ask over the launcher\n.*phone panel pairing\n.*layers: root launcher\n")
string(APPEND check_phone ".*pm: depth 2\n.*pm: close S:system/preferences/forget.xml\n")
string(APPEND check_phone ".*pm: close S:system/preferences/phone.xml\n.*phone done")
add_test(NAME qemu_phone_panels
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/phone_panels.bridge
                 --flash ${phone_panels_flash} ${fw})
set_tests_properties(qemu_phone_panels PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_phone}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|unavailable|does not build|did not come|no glyph|<err> gui:|<err> wm:|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# The player of the pretended phone, which comes and goes with that (docs/architecture/now-playing.md)
add_test(NAME qemu_phone_music
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/phone_music.bridge
                 --flash ${phone_music_flash} ${fw})
set_tests_properties(qemu_phone_music PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files TIMEOUT 60 PASS_REGULAR_EXPRESSION "music done"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|did not come|<err>|bridge: QEMU exited|ZEPHYR FATAL ERROR")

# Now Playing, opened by its sign over the watch face and left to it, with the simulator's phone
# (docs/architecture/now-playing.md)
set(check_music "sign\ntarget: music [^\n]* 72x72\\] [^\n]*\ntargets: 1, 0 bad\n.*layers: root visited\n.*foreground: music\n")
string(APPEND check_music ".*targets: 3, 0 bad\n.*volume\n.*crown turn -2 -8: visited taken\n.*phone/music: [^\n]* volume=50 ")
string(APPEND check_music ".*pause\n.*music/player: playing=0 size=84 [^\n]* turning=0 ")
string(APPEND check_music ".*tracks\n.*music: no picture of cover 5.*music_broken_cover.png.*states\n")
string(APPEND check_music ".*phone goes\n.*music_gone_zh.png.*foreground: music\n.*nav: music waits for the phone\n.*music_none_en.png.*nav: music has the phone\n.*foreground: music\n")
string(APPEND check_music ".*back\n.*crown press: visited taken\n.*layers: root\n.*foreground: none\n.*targets: 0, 0 bad\n")
string(APPEND check_music ".*layers: root visited\n.*foreground: music\n.*layers: root\n.*foreground: none\n.*bridge done")
add_test(NAME qemu_music
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/music.bridge
                 --flash ${music_flash} ${fw})
set_tests_properties(qemu_music PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files TIMEOUT 150
    PASS_REGULAR_EXPRESSION "${check_music}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|unavailable|does not build|did not come|no glyph|<err> gui:|<err> wm:|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering|, bad\n")

# Alerts over the watch face: one closed by the crown, one by its button and one by the side key, one
# with the light, and two in turn around a phone's question
set(check_alerts "alert_sat shown\n.*layers: root alert\n.*shot: alert_sat_en.png, [1-9][0-9]+ lit pixels")
string(APPEND check_alerts ".*crown press: alert taken\n.*layers: root\n.*alert_goal shown\n.*alert_goal closed\n")
string(APPEND check_alerts ".*alerts side\n.*alert_sat shown\n.*alert_sat closed\n.*side press: alert taken\n.*layers: root\n")
string(APPEND check_alerts ".*alerts dark\n.*layers: root\n.*alert_sat shown\n.*alert_sat closed\n")
string(APPEND check_alerts ".*alerts two\n.*alert_goal shown\n.*alert_goal closed\n.*phone panel pairing\n.*phone panel pairing closed\n")
string(APPEND check_alerts ".*alert_sat shown\n.*shot: alert_sat_zh.png, [1-9][0-9]+ lit pixels.*alert_sat closed\n.*layers: root\n.*alerts done")
add_test(NAME qemu_alerts
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/alerts.bridge
                 --flash ${alerts_flash} ${fw})
set_tests_properties(qemu_alerts PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_alerts}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|unavailable|given up|keeps its language|does not build|did not come|no glyph|<err> gui:|<err> wm:|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# Steps on a clock that nobody has set, which has a count and no history; then a week of it, added up
# by hour and by day; its three parts by the crown and by a finger, to the same frames each way, at
# the ends and after the screen's off and on in the middle of a turn, and a place between two parts;
# the goal reached in sight; and the texts in Chinese and by the 12 hour clock, the history anew as
# the page is opened again; and a dash on a watch that counts nothing
set(steps_shot "clock held\n.*clock redrawn\n.*shot: steps_@.png, [1-9][0-9]+ lit pixels\n.*clock running\n.*")
foreach(shot unset_hours today_en hours_en days_en days_end hours_back today_back between_en days_up
        today_down hours_woken goal_en wide_en wide_zh today_zh hours_zh hours_zh12
        days_zh hours_en12 launcher nothing_en)
    string(REPLACE "@" ${shot} shot_${shot} "${steps_shot}")
endforeach()
set(turn_on "crown turn 7 28: launched taken\n.*")
set(turn_back "crown turn -7 -28: launched taken\n.*")
# The parts stand in the middle, drawn for a width of 342 px
math(EXPR part_x "(${screen_w} - 342) / 2")
set(check_steps "steps 1 unset\n.*layers: root launcher launched\n.*foreground: steps\n.*pm: depth 0\n.*steps/days: before=0,0,0,0,0,0,0 today=0,0,0,0,0,0,0 full=10000 goal=10000 mean=0 [^\n]* state=0\n.*.8,432.\n.*.Goal 10,000.\n.*offscreen .Set the time to see when you walked.\n.*${turn_on}${shot_unset_hours}${turn_back}")
string(APPEND check_steps "steps 2 week\n.*health/steps: steps=6450 goal=10000 [^\n]*\n.*steps/hours: values=0,0,0,0,0,0,320,1180,2010,860,310,420,1350,0,0,0,0,0,0,0,0,0,0,0 full=3000 half=1500 from=8 to=9 state=2\n.*steps/days: before=9120,6480,10310,0,5210,8460,0 today=0,0,0,0,0,0,6450 full=10310 goal=10000 mean=6576 day0=5 day1=6 day2=0 day3=1 day4=2 day5=3 day6=4 state=2\n.*${shot_today_en}")
string(APPEND check_steps "steps 3 crown\n.*${turn_on}lv_label .${part_x},72 [0-9]+x[0-9]+. .Today by Hour.\n.*.Most from 8:00 to 9:00 .\n.*.18:00.\n.*${shot_hours_en}${turn_on}lv_label .${part_x},72 [0-9]+x[0-9]+. .Last 7 Days.\n.*.6,576 a day on average.\n.*.Fri.\n.*.Thu.\n.*${shot_days_en}${turn_on}${shot_days_end}${turn_back}${shot_hours_back}${turn_back}${shot_today_back}crown turn 1 4: launched taken\n.*lv_label .${part_x},408 [0-9]+x[0-9]+. .Today by Hour.\n.*${shot_between_en}")
string(APPEND check_steps "steps 4 finger\n.*${shot_days_up}${shot_today_down}")
string(APPEND check_steps "steps 5 dark\n.*${turn_on}the screen off\n.*the screen on\n.*${shot_hours_woken}${turn_back}")
string(APPEND check_steps "steps 6 goal\n.*steps/today: reached=0 wide=0 counted=1\n.*settings/health_set: status=0\n.*alert_goal shown\n.*crown press: alert taken\n.*steps/today: reached=1 wide=0 counted=1\n.*.8,050.\n.*.Goal Reached.\n.*${shot_goal_en}steps/today: reached=1 wide=1 counted=1\n.*${shot_wide_en}")
string(APPEND check_steps "steps 7 chinese\n.*${shot_wide_zh}crown press: launched taken\n.*${shot_today_zh}${turn_on}.12,345.\n.*.目标达成.\n.*lv_label .${part_x},72 [0-9]+x[0-9]+. .今天每小时.\n.*.13 时到 14 时走得最多.\n.*.18 时.\n.*.步数.\n.*.13:15.\n.*${shot_hours_zh}${shot_hours_zh12}${turn_on}.下午1 时到 2 时走得最多.\n.*.下午6时.\n.*lv_label .${part_x},72 [0-9]+x[0-9]+. .最近七天.\n.*.平均每天 7,418 步.\n.*.目标 8,000.\n.*.周五.\n.*.今天.\n.*.1:15.\n.*${shot_days_zh}${turn_back}${shot_hours_en12}")
string(APPEND check_steps "steps 8 press\n.*crown press: launched taken\n.*layers: root launcher\n.*foreground: none\n.*pm: depth 0\n.*${shot_launcher}")
string(APPEND check_steps "steps 9 nothing\n.*foreground: steps\n.*steps/today: reached=0 wide=0 counted=0\n.*.—.\n.*${shot_nothing_en}steps done")
add_test(NAME qemu_steps
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/steps.bridge
                 --flash ${steps_flash} ${fw})
set_tests_properties(qemu_steps PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files FIXTURES_SETUP steps_frames
    TIMEOUT 120
    PASS_REGULAR_EXPRESSION "${check_steps}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|refused|does not build|did not come|no glyph|<err> gui:|<err> wm:|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")
# Each way to a part ends in the frame the first one had
function(steps_same page)
    foreach(frame ${ARGN})
        add_test(NAME qemu_steps_${page}_${frame}
                 COMMAND ${CMAKE_COMMAND} -E compare_files
                         steps_${page}_en.png steps_${page}_${frame}.png)
        set_tests_properties(qemu_steps_${page}_${frame} PROPERTIES FIXTURES_REQUIRED steps_frames)
    endforeach()
endfunction()
steps_same(today back down)
steps_same(hours back woken)
steps_same(days end up)

# The heart rate with the sensor's simulated pulse: what it looks for and then has, on a clock that
# nobody has set; two hours of a day, one of them with a single reading; its three parts by the crown;
# a heart that beats, and one that does not once the watch is off the arm; the light off in the dark
# and as the page is left, and on again with the screen; the texts in Chinese; and the row and the
# switch in Settings, which only a watch with the sensor has
string(REPLACE "steps_@" "heart_@" heart_shot "${steps_shot}")
foreach(shot search_en now_en hours_en week_en off_en now_zh hours_zh week_zh launcher health_en
        switch_en switch_off_en)
    string(REPLACE "@" ${shot} heart_${shot} "${heart_shot}")
endforeach()
set(measures "health/hr_measure: state=")
set(set_time "time/set_local: status=0\n.*")
set(check_heart "heart 1 unset\n.*${measures}1\n.*layers: root launcher launched\n.*foreground: heart\n.*pm: depth 0\n.*heart: on [^\n]*\n.*.--.\n.*.Measuring….\n.*.Keep your arm still.\n.*.Set the time to\nsee your readings.\n.*${heart_search_en}${measures}2\n.*heart/now: state=2 pace=5[2-6] known=1 age=0 hint=0\n.*heart/hours: from=[0,]* to=[0,]* [^\n]* state=0\n.*.5[2-6].\n.*.Current.\n.*")
string(APPEND check_heart "heart 2 day\n.*${set_time}${measures}3\n.*${set_time}${measures}2\n.*health/hr: bpm=6[4-8] confidence=[5-9][0-9] [^\n]*\n.*health/hr_day: day=20261217 low=5[2-6] high=9[4-8] [^\n]*\n.*heart/hours: from=0,0,0,0,0,0,1[2-6],0,0,2[4-8],0,[0,]* to=0,0,0,0,0,0,5[4-8],0,0,2[4-8],0,[0,]* bottom=40 middle=70 top=100 full=60 low=5[2-6] high=9[4-8] range=1 state=2\n.*${heart_now_en}shot: heart_beat_1.png, [1-9][0-9]+ lit pixels\n.*")
string(APPEND check_heart "heart 3 crown\n.*${turn_on}lv_label .${part_x},72 [0-9]+x[0-9]+. .Today by Hour.\n.*.5[2-6]–9[4-8].\n.*.100.\n.*.70.\n.*.40.\n.*.18:00.\n.*${heart_hours_en}${turn_on}lv_label .${part_x},72 [0-9]+x[0-9]+. .Resting Rate.\n.*.Not enough readings yet\nWear your watch all day.\n.*${heart_week_en}")
string(APPEND check_heart "heart 4 off the arm\n.*${measures}3\n.*heart/now: state=3 pace=0 known=1 age=1 hint=0\n.*.6[4-8].\n.*.Just now.\n.*.Put your watch on.\n.*${heart_off_en}shot: heart_rest_1.png, [1-9][0-9]+ lit pixels\n.*${measures}2\n.*")
string(APPEND check_heart "heart 5 dark\n.*${measures}0\n.*heart: off [^\n]*\n.*${measures}1\n.*${measures}2\n.*heart: on [^\n]*\n.*")
string(APPEND check_heart "heart 6 chinese\n.*.次/分.\n.*.当前.\n.*${heart_now_zh}.今天每小时.\n.*${heart_hours_zh}.静息心率.\n.*.读数还不够\n白天请多戴手表.\n.*${heart_week_zh}")
string(APPEND check_heart "heart 7 left\n.*crown press: launched taken\n.*${measures}0\n.*heart: off [^\n]*\n.*foreground: none\n.*${heart_launcher}")
string(APPEND check_heart "heart 8 settings\n.*${health_rows}${heart_health_en}pm: depth 2\n.*lv_label .54,30 [0-9]+x[0-9]+. .Heart Rate.\n.*${row}.Measure All Day.\n.*${heart_switch_en}settings/heart: on=1\n.*settings/heart: on=0\n.*${heart_switch_off_en}heart done")
add_test(NAME qemu_heart
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/heart.bridge
                 --flash ${heart_flash} ${fw})
set_tests_properties(qemu_heart PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files FIXTURES_SETUP heart_frames
    TIMEOUT 240
    PASS_REGULAR_EXPRESSION "${check_heart}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|expected .rate|cannot|refused|does not build|did not come|no glyph|<err>|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# Half a beat later the heart is another one, and off the arm the same: no beat rests for so long
foreach(frames beat rest)
    add_test(NAME qemu_heart_${frames}
             COMMAND ${CMAKE_COMMAND} -E compare_files heart_${frames}_0.png heart_${frames}_1.png)
    set_tests_properties(qemu_heart_${frames} PROPERTIES FIXTURES_REQUIRED heart_frames)
endforeach()
set_tests_properties(qemu_heart_beat PROPERTIES WILL_FAIL TRUE)

# A session of Breathe: each of its shots with as many lit pixels as the flower has then, the breath
# that is felt back on the screen after the dark, no tap of the motor once it was left, and one
# that is over in the dark
set(breathe_shot "[^\n]* lit pixels\n.*")
set(check_breathe "breathe 1 opened\n.*foreground: breathe\n.*. .Breathe.\n.*. .min.\n.*. .Start.\n.*targets: [1-9][0-9]*, 0 bad\n.*breathe/session: start=0 length=0 minutes=2 state=0 .*shot: breathe_ready_en.png, 4${breathe_shot}")
string(APPEND check_breathe "breathe 2 started\n.*wm: breathe: 2 min\n.*shot: breathe_still_en.png, [78][0-9][0-9][0-9] lit pixels\n.*svc_haptics: play score\n.*shot: breathe_in_en.png, 3${breathe_shot}shot: breathe_open.png, 98${breathe_shot}")
string(APPEND check_breathe "breathe 3 dark\n.*the screen off\n.*svc_haptics: play score\n.*svc_haptics: play score\n.*the screen on\n.*shot: breathe_lit.png, 9${breathe_shot}breathe/session: start=[0-9]+ length=2 minutes=2 state=1 flower=0 phase=2 left=2 offer=0 ")
string(APPEND check_breathe ".*breathe 4 offered\n.*. .2 minutes left.\n.*. .End.\n.*targets: 1, 0 bad\n.*shot: breathe_offer_en.png, ${breathe_shot}breathe/session: [^\n]* offer=0 .*crown press: launched taken\n.*wm: breathe: left\n.*breathe 5 left\n")
string(APPEND check_breathe ".*breathe 6 again\n.*breathe/session: [^\n]* length=0 minutes=2 state=0 .*wm: breathe: 1 min\n.*svc_haptics: play score\nbreathe 7 over\n.*wm: breathe: over after 60000 ms\n.*breathe/session: [^\n]* state=2 [^\n]* done_minutes=1 done_seconds=0 breaths=7\n.*. .1 minute, 7 breaths.\n.*targets: 2, 0 bad\n")
string(APPEND check_breathe ".*breathe 8 language\n.*. .1 分钟，呼吸 7 次.\n.*shot: breathe_ready_zh.png, 4${breathe_shot}shot: breathe_out_zh.png, ${breathe_shot}wm: breathe: over after [0-9]+ ms\n.*foreground: breathe\n.*crown press: launched taken\n.*breathe done")
add_test(NAME qemu_breathe
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/breathe.bridge
                 --flash ${breathe_flash} ${fw})
set_tests_properties(qemu_breathe PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 120
    PASS_REGULAR_EXPRESSION "${check_breathe}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|not sent|no memory|no pulse|does not build|did not come|no glyph|<err> gui:|<err> wm:|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering|breathe 5 left\n.*play score.*breathe 6 again")
# A session that keeps the screen lit, under an alert, a phone's question, the power menu and the
# battery's panel; silent and in the dark with the last of the battery; and gone with a restart
set(session_on "breathe/session: [^\n]* length=2 minutes=2 state=1 .*")
set(check_among "among 1 alert\n.*alert_sat shown\n.*crown press: alert taken\n.*${session_on}among 2 question\n.*phone panel pairing\n.*crown press: phone taken\n.*${session_on}among 3 held\n.*power: menu open\n.*crown press: power taken\n.*${session_on}")
string(APPEND check_among "among 4 low\n.*battery panel 2 at 20%\n.*crown press: battery taken\n.*svc_haptics: play score\n.*${session_on}among 5 critical\n.*battery panel 3 at 5%\n.*crown press: battery taken\n.*among 6 silent\n.*port: panel off\n.*among 7 charged\n.*svc_haptics: play score\n.*${session_on}")
string(APPEND check_among "among 8 restart\n.*reboot: now\n.*Booting Zephyr.*breathe/session: no value\n.*layers: root\n.*among done")
add_test(NAME qemu_breathe_among
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/breathe_among.bridge
                 --flash ${breathe_among_flash} ${fw})
set_tests_properties(qemu_breathe_among PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 120
    PASS_REGULAR_EXPRESSION "${check_among}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|not sent|no memory|no pulse|given up|did not come|<err> gui:|<err> wm:|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering|breathe: 2 min\n.*panel off.*among 5 critical|among 6 silent\n.*play score.*among 7 charged|reboot: now\n.*play score.*among done")

# The side key and the control center (docs/architecture/control-center.md): each way out over the
# face; what a button switches, in the topics; a phone that is not there or cannot ring; a question
# over it; the pages over the buttons; the launcher under it at rest, and moving as the key is
# pressed, which is then open; Settings from its button; the second page of Steps, to the same frame;
# a session of Breathe, which goes on; and Chinese. An application under it is in
# mps2_app_tests.cmake
set(center_opens "wm: control center opens after [0-9]+ ms\n")
set(center_closed "wm: control center closed\n")
set(control_layers "layers: root control\n")
set(check_control "control face\n.*side press: root taken\n.*${center_opens}.*${control_layers}.*side press: control taken\n.*${center_closed}.*layers: root\n")
string(APPEND check_control ".*control crown\n.*${center_opens}.*crown press: control taken\n.*${center_closed}")
string(APPEND check_control ".*control pull\n.*${center_opens}.*${center_closed}.*layers: root\n")
string(APPEND check_control ".*control rise\n.*control center follows the finger\n.*${center_closed}.*layers: root\n.*control center follows the finger\n.*${control_layers}.*crown press: control taken\n.*layers: root launcher\n")
string(APPEND check_control ".*control dark\n.*${center_opens}.*${center_closed}.*layers: root\n")
string(APPEND check_control ".*control buttons\n.*settings/haptics: on=0\n.*svc_haptics: play alert\n.*settings/haptics: on=1\n.*power/saver: on=1 .*notice: @control.no_phone\n.*notice: @control.old_app\n.*power/saver: on=0 ")
string(APPEND check_control ".*control question\n.*phone panel pairing\n.*side press: phone ignored\n.*layers: root control phone\n.*crown press: phone taken\n.*${control_layers}")
string(APPEND check_control ".*control brightness\n.*layers: root control control_brightness\n.*settings/display: brightness=[^\n]*\n.*crown press: control_brightness taken\n.*${control_layers}")
string(APPEND check_control ".*control light\n.*layers: root control control_light\n.*side press: control_light taken\n.*${control_layers}.*${center_closed}")
string(APPEND check_control ".*control launcher\n.*side press: launcher taken\n.*${center_opens}.*layers: root launcher control\n.*${center_closed}.*layers: root launcher\n.*layers: root\n.*side press: launcher taken\n.*${center_opens}.*${center_closed}.*layers: root launcher\n")
string(APPEND check_control ".*control settings\n.*${center_opens}.*${center_closed}.*foreground: preferences\n.*side press: launched taken\n.*${center_opens}.*${center_closed}.*crown press: launched taken\n.*layers: root launcher\n.*grid -${pitch} 0 zoom 220 preview 0\n")
string(APPEND check_control ".*control steps\n.*side press: launched taken\n.*${center_opens}.*${center_closed}.*foreground: steps\n")
string(APPEND check_control ".*control breathe\n.*side press: launched taken\n.*${center_opens}.*layers: root launcher launched control\n.*${center_closed}breathe/session: [^\n]* state=1 .*wm: breathe: left\n.*${center_closed}.*control silent\n.*foreground: preferences\n.*crown press: launched taken\n.*layers: root\n")
string(APPEND check_control ".*control chinese\n.*${center_opens}.*crown press: control_light taken\n.*${center_closed}.*control done")
add_test(NAME qemu_control_center
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/control_center.bridge
                 --flash ${control_center_flash} ${fw})
set_tests_properties(qemu_control_center PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files FIXTURES_SETUP control_center_frames TIMEOUT 120
    PASS_REGULAR_EXPRESSION "${check_control}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|given up|does not build|did not come|no glyph|<err> gui:|<err> wm:|<wrn> wm: control|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering|breathe: left\n.*play score.*control silent")

add_test(NAME qemu_control_center_steps
         COMMAND ${CMAKE_COMMAND} -E compare_files control_steps_before.png control_steps_after.png
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(qemu_control_center_steps PROPERTIES FIXTURES_REQUIRED control_center_frames)

# Do Not Disturb from the center, with its service: an hour by one of three ways, which holds a
# reminder back and nothing that asks or warns, and off by a tap; then with a period, which the button
# waits for, by one of two
set(check_control_quiet "quiet 1 hour\n.*${center_opens}.*quiet/now: on=0 look=0 day=0 minute=0\n.*layers: root control control_quiet\n.*.For 1 Hour.\n.*.Until 22:30.\n.*.Until Morning.\n.*.Until 9:00 tomorrow.\n.*.Always On.\n.*.Until you turn it off.\n.*${control_layers}.*quiet/now: on=1 look=2 day=1 minute=1350\n.*.Until 22:30.\n.*${center_closed}")
string(APPEND check_control_quiet ".*quiet 2 held\n.*alert_sat not shown: Do Not Disturb\n.*alert_goal not shown: Do Not Disturb\n")
string(APPEND check_control_quiet ".*quiet 2 asked\n.*play alert\n.*phone panel pairing\n.*battery panel 2 .*battery panel 3 .*power: menu open\n.*crown press: power taken\n")
# Nothing is felt between the question and the search but what the search gives
string(APPEND check_control_quiet ".*quiet 2 still\n.*phone panel pairing\n.*quiet 2 search\n.*play search\n.*phone panel locate\n.*phone panel locate closed\n")
string(APPEND check_control_quiet ".*quiet 3 off\n.*${center_opens}.*${control_layers}.*quiet/now: on=0 look=0 day=0 minute=0\n")
string(APPEND check_control_quiet ".*quiet 4 period\n.*quiet/now: on=0 look=1 day=1 minute=1320\n.*.At 22:00.\n.*.1 小时.\n.*.到明天上午7:00.\n.*.到自动时段结束.\n.*.到明天上午7:00.\n.*${control_layers}.*quiet/now: on=1 look=2 day=2 minute=420\n.*.到上午7:00.\n.*quiet/now: on=0 look=1 day=1 minute=1320\n.*${center_closed}.*quiet done")
add_test(NAME qemu_control_quiet
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/control_quiet.bridge
                 --flash ${control_quiet_flash} ${fw})
set_tests_properties(qemu_control_quiet PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_control_quiet}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|given up|alert_sat shown|alert_goal shown|quiet 2 still\n([^\n]*\n)*[^\n]*play [^\n]*\n([^\n]*\n)*quiet 2 search|does not build|did not come|no glyph|<err> gui:|<err> wm:|<wrn> wm: control|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# The sheet comes soon after the key, and moves as well as the launcher does
add_test(NAME qemu_control_motion
         COMMAND ${CMAKE_COMMAND} -DBRIDGE=${bridge} -DFIRMWARE=${fw} -DFLASH=${control_motion_flash}
                 -DSCRIPT=${janus_root}/tests/scripts/control_motion.bridge
                 -P ${janus_root}/tests/scripts/control_motion.cmake)
set_tests_properties(qemu_control_motion PROPERTIES FIXTURES_REQUIRED qemu_flash_files TIMEOUT 90)

# The face picker, opened, its card in the middle framed all round, Minimal scrolled to the middle
# and put on from it, opened again, dragged from the left edge, which leaves it open, and closed by
# a tap on Minimal, the face in use. Minimal in the middle is live: held half way through a drag,
# it is drawn again as its second goes on, twice; the layers are the root's alone after the tap.
# Minimal is tried as the system starts, and the picker tries no face as it opens
# The touch reader's lines of the next tap may come before the console's "frame"
set(frame_pixels "")
foreach(at "0 61" "0 391" "-138 227" "136 227" "-125 74" "124 74" "-125 379" "124 379")
    separate_arguments(at)
    list(GET at 0 x)
    list(GET at 1 y)
    math(EXPR x "${screen_w} / 2 + ${x}")
    string(APPEND frame_pixels "pixel ${x} ${y}: 383838\n")
endforeach()
add_test(NAME qemu_face_pick_close
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/face_pick_close.bridge
                 --flash ${face_pick_close_flash} ${fw})
set_tests_properties(qemu_face_pick_close PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION
        "face: 1 faces tried in [0-9]+ ms\n.*picker: minimal live\n.*picker opened\n${frame_pixels}([^\n]*screen: [^\n]*\n)*frame\n.*picker: minimal drawn while scrolling, second [0-9]+\n.*picker: minimal drawn while scrolling, second [0-9]+\n.*minimal live\n.*picker: minimal on, [0-9]+ ms after the tap\n.*put on\n.*picker opened again\n.*layer: drag right from 5,247, edge left: nobody takes it, no rule of picker's fits\n.*layers: root picker\n.*edge kept\n.*picker: minimal on, [0-9]+ ms after the tap\n.*layers: root\n.*bridge done"
    FAIL_REGULAR_EXPRESSION
        "No memory|cannot|does not|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering|faces tried as it opens")

# The board's clock goes at the machine's: 4 s of one are 4 s of the other
# (tests/scripts/clock_rate.cmake)
add_test(NAME qemu_clock_rate
         COMMAND ${CMAKE_COMMAND} -DBRIDGE=${bridge} -DFIRMWARE=${fw} -DFLASH=${clock_rate_flash}
                 -DSCRIPT=${janus_root}/tests/scripts/clock_rate.bridge
                 -P ${janus_root}/tests/scripts/clock_rate.cmake)
set_tests_properties(qemu_clock_rate PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 60)

# Input the way the web page sends it (tests/scripts/host_clock.bridge)
add_test(NAME qemu_host_clock
         COMMAND ${bridge} --host-clock --script ${janus_root}/tests/scripts/host_clock.bridge
                 --flash ${host_clock_flash} ${fw})
set_tests_properties(qemu_host_clock PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION "\nfirst\n.*sim_screen: press 205 100\n.*sim_screen: release 205 100 .*\nlast\n"
    FAIL_REGULAR_EXPRESSION "ZEPHYR FATAL ERROR|bridge: QEMU exited|did not come")

# The test GUI clock's contract: every reply in order, held wall time excluded after "run", and
# the held loop keeping service deliveries and drawing off the GUI thread until released
set(check_gui_clock "clock running\n.*clock: cannot step while running\n.*clock: cannot redraw while running\n.*clock: cannot run while running\n.*clock held\n.*clock: cannot hold while held\n.*clock held at 0\n.*clock: bad arguments\n.*clock: bad arguments\n.*clock redrawn\n.*clock stepped 5\n.*clock held at 5\n.*clock running\n.*clock running at [0-9][0-9]?[0-9]?\n")
string(APPEND check_gui_clock ".*clock held\n.*layers: root\n.*clock running\n.*battery panel 2 at 20%.*layers: root battery\n")
string(APPEND check_gui_clock ".*clock held\n.*layers: root battery\n.*clock stepped 5\n.*layers: root\n.*clock running\n.*gui clock short\n")
# The short touch, nothing but its own lines and the root's; then the hold, and the picker
string(APPEND check_gui_clock "([^\n]*sim_screen: [^\n]*\n)*layers: root\n.*gui clock long\n.*hold at 205,247: root takes it: hold\n.*layers: root picker\n.*gui clock done")
add_test(NAME qemu_gui_clock
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/gui_clock.bridge
                 --flash ${gui_clock_flash} ${fw})
set_tests_properties(qemu_gui_clock PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION "${check_gui_clock}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|did not settle|did not come|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# A drag of 1000 moves sent at once, four times what the board's ring holds (screen_link.h): the
# bridge keeps the rest waiting until there is room, and the board takes every one of them, in
# order, while it draws the drag and the bridge answers its boxes through the RAM
set(burst ${CMAKE_BINARY_DIR}/touch_burst.bridge)
set(lines "wait 300\np 400 250\n")
foreach(i RANGE 1 1000)
    math(EXPR x "400 - ${i} * 2 / 5")
    string(APPEND lines "m ${x} 250\n")
endforeach()
string(APPEND lines "r\nwait 1500\nx echo bridge done\nwait 300\n")
file(WRITE ${burst} "# Written by tests/scripts/mps2_tests.cmake for qemu_touch_burst\n${lines}")
add_test(NAME qemu_touch_burst
         COMMAND ${bridge} --script ${burst} --flash ${touch_burst_flash} ${fw})
set_tests_properties(qemu_touch_burst PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION
        "sim_screen: press 400 250\n.*bridge: the board's touch ring was full, [0-9]+ points waited\n.*sim_screen: release 0 250 after 1000 moves\n.*bridge done"
    FAIL_REGULAR_EXPRESSION
        "stopped answering|unknown point|a point without|is lost|cannot|ZEPHYR FATAL ERROR|bridge: QEMU exited")

# /user kept over a restart: the first run, on a new flash file, changes the brightness, sets
# Modular's colour and puts Minimal on, and has storage write them at once (flush_user); the
# second, QEMU and the firmware started over on the same file, reads them back: Minimal is in
# use, and Modular has its colour. The /sys image goes in at the first start only: it did not
# change.
add_test(NAME qemu_user_kept_first
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/user_kept_1.bridge
                 --flash ${user_kept_flash} ${fw})
set_tests_properties(qemu_user_kept_first PROPERTIES
    TIMEOUT 60
    FIXTURES_REQUIRED qemu_flash_files
    FIXTURES_SETUP qemu_user_kept
    PASS_REGULAR_EXPRESSION
        "bridge: [^\n]*sys.img put into [^\n]*qemu_user_kept.flash.bin\n.*settings/display_set: status=0\n.*face/watchface_set: status=0\n.*face: minimal\n.*face/watchface_set: status=0\n.*flush_user: written\n.*settings/display: brightness=30 .*bridge done"
    FAIL_REGULAR_EXPRESSION "cannot|did not come|ZEPHYR FATAL ERROR|bridge: QEMU exited")
add_test(NAME qemu_user_kept
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/user_kept_2.bridge
                 --flash ${user_kept_flash} ${fw})
set_tests_properties(qemu_user_kept PROPERTIES
    TIMEOUT 60
    FIXTURES_REQUIRED qemu_user_kept
    PASS_REGULAR_EXPRESSION
        "settings/display: brightness=30 .*face/watchface: name=\"?minimal\"? .*face/watchface: name=\"?modular\"? opt0=1 .*bridge done"
    FAIL_REGULAR_EXPRESSION "put into|cannot|did not come|ZEPHYR FATAL ERROR|bridge: QEMU exited")

# The power cut in the middle of a write to /user (nand_cut.bridge): the board starts over, as
# the watch does when the power comes back, and /user has the last brightness written whole
add_test(NAME qemu_nand_cut
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/nand_cut.bridge
                 --flash ${nand_cut_flash} ${fw})
set_tests_properties(qemu_nand_cut PROPERTIES
    TIMEOUT 120
    FIXTURES_REQUIRED qemu_flash_files
    PASS_REGULAR_EXPRESSION
        "flush_user: written\n.*nand: power cut (writing|erasing) block [0-9]+[^\n]*\n.*Booting Zephyr.*settings/display: brightness=30 .*flush_user: written\n.*settings/display: brightness=55 .*bridge done"
    FAIL_REGULAR_EXPRESSION "cannot|did not come|ZEPHYR FATAL ERROR|bridge: QEMU exited|written again")

# The watchdog (watchdog.bridge): fed, no reset for the 20 s the script waits by the board's
# clock, well over twice its timeout; a hang of the gui thread is found by the supervisor, which
# stops feeding it, and the board resets and comes up again
add_test(NAME qemu_watchdog
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/watchdog.bridge
                 --flash ${watchdog_flash} ${fw})
set_tests_properties(qemu_watchdog PROPERTIES
    TIMEOUT 180
    FIXTURES_REQUIRED qemu_flash_files
    PASS_REGULAR_EXPRESSION
        "watchdog: on, [0-9]+ ms\n.*uptime: [2-9][0-9][0-9][0-9][0-9] ms\n.*hang: now\n.*watchdog: gui has not checked in for [0-9]+ ms: the board resets\n.*Booting Zephyr[^\n]*\n[^\n]*watchdog: on.*bridge done"
    FAIL_REGULAR_EXPRESSION "cannot|did not come|ZEPHYR FATAL ERROR|bridge: QEMU exited")

# The faces kept over a restart, with storage turning the engine's values down at first
# (post_full on): the engine keeps them and posts them again once there is room (post_full off);
# the second run, QEMU and the firmware started over on the same file, reads the last of each
# back at boot.
add_test(NAME qemu_face_full_first
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/face_full_1.bridge
                 --flash ${face_full_flash} ${fw})
set_tests_properties(qemu_face_full_first PROPERTIES
    TIMEOUT 60
    FIXTURES_REQUIRED qemu_flash_files
    FIXTURES_SETUP qemu_face_full
    PASS_REGULAR_EXPRESSION
        "post_full: on\n.*svc_storage: face/modular not posted, every posted entry is taken\n.*face: face/modular waits to be saved\n.*face: face/use waits to be saved\n.*post_full: off\n.*face: the values that waited are taken\n.*flush_user: written\n.*bridge done"
    FAIL_REGULAR_EXPRESSION "cannot|did not come|ZEPHYR FATAL ERROR|bridge: QEMU exited")
add_test(NAME qemu_face_full
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/face_full_2.bridge
                 --flash ${face_full_flash} ${fw})
set_tests_properties(qemu_face_full PROPERTIES
    TIMEOUT 60
    FIXTURES_REQUIRED qemu_face_full
    PASS_REGULAR_EXPRESSION
        "face/watchface: name=\"?minimal\"? .*face/watchface: name=\"?modular\"? opt0=3 .*bridge done"
    FAIL_REGULAR_EXPRESSION
        "put into|cannot|did not come|waits to be saved|ZEPHYR FATAL ERROR|bridge: QEMU exited")

# /sys broken, then mended: a shot with --sys-broken has /sys all 0xff and the recovery screen,
# the next one without it puts the build's sys.img back and the root comes up. Then the marker
# the page's "sys_break" leaves next to the flash file breaks it again with no option, as for
# every bridge started on that file until "sys_fix": the screen holds the recovery screen.
set(sys_marker ${sys_broken_flash}.sys_broken)
add_test(NAME qemu_sys_broken_first
         COMMAND ${bridge} --sys-broken --shot ${CMAKE_BINARY_DIR}/qemu_sys_broken.png
                 --flash ${sys_broken_flash} ${fw})
set_tests_properties(qemu_sys_broken_first PROPERTIES
    TIMEOUT 60
    FIXTURES_REQUIRED qemu_flash_files
    FIXTURES_SETUP qemu_sys_broken_1
    PASS_REGULAR_EXPRESSION
        "bridge: a broken /sys put into [^\n]*qemu_sys_broken.flash.bin\n.*gui: /sys is not mounted, showing the recovery screen\n.*shot: [^\n]*, [1-9][0-9]+ lit pixels"
    FAIL_REGULAR_EXPRESSION "sys.img put into|ZEPHYR FATAL ERROR|bridge: QEMU exited")
add_test(NAME qemu_sys_broken_mended
         COMMAND ${bridge} --shot ${CMAKE_BINARY_DIR}/qemu_sys_mended.png
                 --flash ${sys_broken_flash} ${fw})
set_tests_properties(qemu_sys_broken_mended PROPERTIES
    TIMEOUT 60
    FIXTURES_REQUIRED qemu_sys_broken_1
    FIXTURES_SETUP qemu_sys_broken_2
    PASS_REGULAR_EXPRESSION
        "bridge: [^\n]*sys.img put into [^\n]*qemu_sys_broken.flash.bin\n.*shot: [^\n]*, [1-9][0-9]+ lit pixels"
    FAIL_REGULAR_EXPRESSION
        "a broken /sys|recovery screen|cannot|ZEPHYR FATAL ERROR|bridge: QEMU exited")
add_test(NAME qemu_sys_marker_new COMMAND ${CMAKE_COMMAND} -E touch ${sys_marker})
set_tests_properties(qemu_sys_marker_new PROPERTIES
    FIXTURES_REQUIRED qemu_sys_broken_2
    FIXTURES_SETUP qemu_sys_marker)
add_test(NAME qemu_sys_broken
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/sys_broken.bridge
                 --flash ${sys_broken_flash} ${fw})
set_tests_properties(qemu_sys_broken PROPERTIES
    TIMEOUT 60
    FIXTURES_REQUIRED qemu_sys_marker
    PASS_REGULAR_EXPRESSION
        "bridge: a broken /sys put into [^\n]*qemu_sys_broken.flash.bin\n.*gui: /sys is not mounted, showing the recovery screen\n.*lv_image \\[[0-9]+,[0-9]+ 64x64\\]\n *lv_label [^\n]*\"System files damaged\"\n.*bridge done"
    FAIL_REGULAR_EXPRESSION "sys.img put into|ZEPHYR FATAL ERROR|bridge: QEMU exited")
add_test(NAME qemu_sys_marker_gone COMMAND ${CMAKE_COMMAND} -E rm -f ${sys_marker})
set_tests_properties(qemu_sys_marker_gone PROPERTIES FIXTURES_CLEANUP qemu_sys_marker)

set(check_battery "layers: root\n.*battery panel 2 at 20%.*shot: low.png, [1-9][0-9]+ lit pixels.*side press: battery ignored\n.*layers: root battery\n")
string(APPEND check_battery ".*power/saver: on=1 available=1.*power/profile: timeout_s=5 brightness=25 wrist=0 slow_advertising=1")
string(APPEND check_battery ".*battery panel 1.*shot: saver.png, [1-9][0-9]+ lit pixels.*power/saver: on=0 available=1.*power/profile: timeout_s=38 brightness=56 wrist=1")
string(APPEND check_battery ".*power/saver: on=0 available=0.*battery panel 3 at 5%.*shot: critical.png, [1-9][0-9]+ lit pixels.*side press: battery ignored\n.*layers: root\n.*power/saver: on=0")
string(APPEND check_battery ".*shot: controls.png, [1-9][0-9]+ lit pixels.*settings/display: brightness=56 .*power/profile: timeout_s=38 brightness=56 wrist=1.*layers: root\n.*battery done")
add_test(NAME qemu_battery
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/battery.bridge
                 --flash ${battery_flash} ${fw})
set_tests_properties(qemu_battery PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_battery}"
    FAIL_REGULAR_EXPRESSION "cannot|battery panel unavailable|<err> gui:|<err> wm:|ZEPHYR FATAL ERROR|bridge: QEMU exited|did not come|stopped answering")

add_test(NAME qemu_power_menu
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/power_menu.bridge
                 --flash ${power_menu_flash} ${fw})
set_tests_properties(qemu_power_menu PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION
        "shot: power_menu.png, [1-9][0-9]+ lit pixels.*side press: power ignored\n.*layers: root power\n.*layers: root power\n.*layers: root\n.*power off confirmed: a simulator stays on\n.*layers: root\n.*bridge done"
    FAIL_REGULAR_EXPRESSION
        "cannot|does not build|power off confirmed.*power off confirmed|<err> gui:|<err> wm:|<err> svc_storage:|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering")

# A contact on a sleeping user's arm: the picker it opens goes with the light, the contact opens
# nothing as the screen lights again until it has lifted, and the power menu goes with the light too
add_test(NAME qemu_night
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/night.bridge
                 --flash ${night_flash} ${fw})
set_tests_properties(qemu_night PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION
        "picker: cards live.*layers: root picker\n.*layer: picker goes with the light\n.*layers: root\n.*still there\n.*layers: root\n.*picker: cards live.*layers: root picker\n.*layer: picker goes with the light\n.*layers: root power\n.*layer: power goes with the light\n.*layers: root\n.*bridge done"
    FAIL_REGULAR_EXPRESSION
        "No memory|cannot|<err> gui:|<err> wm:|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering|goes with the light\n.*still there[^\n]*\n[^\n]*root picker")

# The crown and the side key as the simulator's page moves them, by the board's pins: the crown
# pressed and turned, the side key pressed and held, both at once, and the screen left alone
set(check_sim_keys "keys 1 crown\n.*crown pressed\n.*crown released\n.*layers: root launcher\n.*grid 0 0 zoom 220 preview 0\n.*svc_haptics: play detent\n.*grid 0 0 zoom 2[3-9][0-9] preview 0\n.*layers: root\n.*")
string(APPEND check_sim_keys "keys 2 side\n.*down key pressed\n.*down key released\n.*control center opens.*layers: root control\n.*power: menu open\n.*layers: root control power\n.*control center closed\n.*layers: root\n.*down key pressed\n.*power: menu open\n.*down key released\n.*layers: root power\n.*layers: root\n.*")
string(APPEND check_sim_keys "keys 3 both\n.*crown pressed\n[^\n]*down key pressed\n[^\n]*down key released\n[^\n]*crown released\n.*control center opens.*layers: root launcher control\n.*control center closed\n.*")
string(APPEND check_sim_keys "keys 4 dark\n.*panel off\n.*shot: keys_dark.png, 0 lit pixels\n.*shot: keys_turned.png, 0 lit pixels\n.*panel wake\n.*shot: keys_side.png, [1-9][0-9]+ lit pixels\n.*layers: root\n.*panel off\n.*panel wake\n.*shot: keys_touched.png, [1-9][0-9]+ lit pixels\n.*layers: root\n.*bridge done")
add_test(NAME qemu_sim_keys
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/sim_keys.bridge
                 --flash ${sim_keys_flash} ${fw})
set_tests_properties(qemu_sim_keys PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_sim_keys}"
    FAIL_REGULAR_EXPRESSION
        "keys 2 side\n.*svc_haptics: play detent|unknown (key|line)|cannot|<err> gui:|<err> wm:|ZEPHYR FATAL ERROR|bridge: QEMU exited|did not come|stopped answering")

# How little of the heap was free is logged as the panel goes off, once it was less than before
set(check_heap "heap: [0-9]+ of [0-9]+ bytes free, [0-9]+ at least since the start\n")
add_test(NAME qemu_heap_mark
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/heap_mark.bridge
                 --flash ${heap_mark_flash} ${fw})
set_tests_properties(qemu_heap_mark PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_heap}.*heap used\n.*mem: heap at .*${check_heap}.*bridge done"
    FAIL_REGULAR_EXPRESSION
        "${check_heap}.*${check_heap}.*heap used|cannot|did not come|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering")

# The simulator's page, without a browser: no control on it is without a use and its texts are in
# both languages; then every control used as a hand uses it, with this firmware behind the page.
# Before its version 22, Node.js has to be told to have a WebSocket
set(sim_page node --experimental-websocket ${janus_root}/tests/scripts/sim_page.mjs)
add_test(NAME sim_page COMMAND ${sim_page})
set_tests_properties(sim_page PROPERTIES
    TIMEOUT 30 PASS_REGULAR_EXPRESSION "sim_page: ok, [1-9][0-9]+ controls, [1-9][0-9]+ texts")
add_test(NAME qemu_sim_page COMMAND ${sim_page} janus ${bridge} ${sim_page_flash} ${fw})
set_tests_properties(qemu_sim_page PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 120
    PASS_REGULAR_EXPRESSION "sim_page: ok, [1-9][0-9]+ controls of janus")

# Every system page and panel has targets a finger gets, and is opened and closed as fingers tap
add_test(NAME qemu_targets
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/targets.bridge
                 --flash ${targets_flash} ${fw})
set_tests_properties(qemu_targets PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 120
    PASS_REGULAR_EXPRESSION
        "page root\n.*target: phone [^\n]*\n.*targets: 5, 0 bad\n.*pm: depth 0\n.*page title\n.*pm: depth 0\n.*pm: depth 1\n.*pm: depth 0\n.*page general\n.*pm: depth 1\ntarget: back [^\n]*\ntarget: about [^\n]*\n.*targets: 4, 0 bad\n.*page about\n.*pm: depth 2\ntarget: back [^\n]*\n.*targets: 1, 0 bad\n.*pm: depth 1\n.*page datetime\n.*pm: depth 2\n.*targets: 2, 0 bad\n.*targets: 3, 0 bad\n.*page date\n.*pm: depth 3\n.*targets: 6, 0 bad\n.*page time\n.*pm: depth 3\n.*targets: 5, 0 bad\n.*pm: depth 1\n.*page language\n.*targets: 3, 0 bad\n.*pm: depth 0\n.*page end\n.*targets: 4, 0 bad\n.*page display\n.*pm: depth 1\n.*target: level [^\n]*\n.*targets: 4, 0 bad\n.*page timeout\n.*pm: depth 2\n.*targets: 6, 0 bad\n.*page vibration\n.*pm: depth 1\n.*targets: 2, 0 bad\n.*page health\n.*pm: depth 1\ntarget: back [^\n]*\n.*targets: 3, 0 bad\n.*page heart\n.*pm: depth 2\n.*targets: 2, 0 bad\n.*pm: depth 1\n.*page sit\n.*pm: depth 2\n.*targets: 5, 0 bad\n.*page interval\n.*pm: depth 3\n.*targets: 6, 0 bad\n.*pm: depth 0\n.*page quiet\n.*pm: depth 1\n.*targets: 5, 0 bad\n.*page quiet_for\n.*pm: depth 2\n.*targets: 3, 0 bad\n.*page daytime\n.*pm: depth 2\n.*targets: 5, 0 bad\n.*page phone\n.*pm: depth 1\n.*targets: 3, 0 bad\n.*page forget\n.*pm: depth 2\n.*targets: 3, 0 bad\n.*panel power\n.*target: battery [^\n]*\n.*targets: 3, 0 bad\n.*panel battery\n.*layers: root launcher battery\n.*targets: 2, 0 bad\n.*panel pairing\n.*targets: 2, 0 bad\n.*panel locate\n.*targets: 1, 0 bad\n.*panel sat\n.*targets: 1, 0 bad\n.*panel goal\n.*targets: 1, 0 bad\n.*bridge done"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot|<err> gui:|<err> wm:|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering|, bad\n")

# The face alone on the strip, and the system's surfaces in the launcher: nothing of a test's
set(check_smoke "layers: root\n.*root: .face.\nforeground: none\n.*\napps: preferences [^\n,]*, steps [^\n,]*, breathe [^\n,]*, music [^\n,]*, heart [^\n,]*\n.*10:09.*bridge done")
set(check_charge_screen "charger: unplugged, 8 mA.*charger: unplugged, 96 mA.*charger: unplugged, 8 mA.*bridge done")
foreach(scenario smoke charge_screen)
    add_test(NAME qemu_${scenario}
             COMMAND ${bridge} --script ${janus_root}/tests/scripts/${scenario}.bridge
                     --flash ${${scenario}_flash} ${fw})
    set_tests_properties(qemu_${scenario} PROPERTIES
        TIMEOUT 60 FIXTURES_REQUIRED qemu_flash_files
        PASS_REGULAR_EXPRESSION "${check_${scenario}}"
        FAIL_REGULAR_EXPRESSION "unknown command|bad arguments|ZEPHYR FATAL ERROR|bridge: QEMU exited|did not come|stopped answering")
endforeach()

# Each script owns its flash image and its screenshot names. A comparison
# requires the run that produced both frames, including for filtered CTest runs.
set(check_settings "crown press: root taken\n.*grid 0 0 zoom 220 preview 0\n.*layers: root launcher launched\n.*foreground: preferences\n.*grid -${pitch} 0 zoom 220 preview 0\n.*lv_label .54,30 [0-9]+x[0-9]+. .Settings.\n.*crown press: launched taken\n.*layers: root launcher\n.*foreground: none\n.*grid -${pitch} 0 zoom 220 preview 0\n.*shot: launcher_settings_tapped.png, [1-9][0-9]+ lit pixels\n.*layers: root launcher launched\n.*foreground: preferences\n.*lv_label .54,30 [0-9]+x[0-9]+. .Settings.\n.*crown press: launched taken\n.*layers: root launcher\n.*foreground: none\n.*grid -${pitch} 0 zoom 220 preview 0\n.*shot: launcher_settings_again.png, [1-9][0-9]+ lit pixels\n.*settings done")
# The grid of the firmware given out, whose few icons are seen whole around the first, the watch
# face in the middle. Whatever takes it from its place, it comes back to it: a finger, a turn of the crown both ways, a tap taken back. A turn all
# the way opens the watch face, and so does one press, at rest, in an overview and under a finger.
set(pair_away "grid -[1-9][0-9]* [0-9-]+ zoom 220 preview 0\n.*")
set(pair_home "grid 0 0 zoom 220 preview 0\n.*")
set(pair_shot "[1-9][0-9]+ lit pixels\n.*")
set(check_pair "icons used 76800 peak 76800 entries 6 .*${pair_home}shot: launcher_pair_rest.png, ${pair_shot}")
string(APPEND check_pair "pair 1 pull\n.*${pair_away}${pair_home}shot: launcher_pair_pulled.png, ${pair_shot}")
string(APPEND check_pair "pair 2 turn\n.*grid 0 0 zoom [23][0-9]+ preview [1-9][0-9]+\n.*shot: launcher_pair_growing.png, ${pair_shot}${pair_home}shot: launcher_pair_turned.png, ${pair_shot}")
string(APPEND check_pair "pair 3 slide\n.*interrupt at -[1-9][0-9]* 0\n.*${pair_home}layers: root launcher\n.*shot: launcher_pair_interrupted.png, ${pair_shot}")
string(APPEND check_pair "pair 4 overview\n.*grid 0 0 zoom 1[0-9]+ preview 0\n.*shot: launcher_pair_overview.png, ${pair_shot}crown press: launcher taken\n.*layers: root\nroot: .face.\n.*")
string(APPEND check_pair "pair 5 finger\n.*crown press: root taken\n.*${pair_away}crown press: launcher taken\n.*layers: root\nroot: .face.\n.*")
string(APPEND check_pair "pair 6 open\n.*crown press: root taken\n.*crown turn 7 28: launcher taken\n.*layers: root\nroot: .face.\n.*")
string(APPEND check_pair "pair 7 press\n.*crown press: root taken\n.*${pair_home}clock held\n.*crown press: launcher taken\n.*clock stepped 60\ngrid 0 0 zoom 220 preview 0\n.*clock running\n.*layers: root\nroot: .face.\n.*pair done")
# The same grid, left for an application: it goes half as far as the finger, and back to that one
rest_check(check_rest preferences steps "-7[0-9] -8[0-9]" "")

launcher_tests(${launcher_cases})
compare_grid(settings tapped again)
compare_grid(pair rest pulled)
compare_grid(pair rest turned)
compare_grid(pair rest interrupted)
compare_rest()
compare_grid(rest second pulled)

# What the user saw reaches the power diary under its name, each stay in front counted once, and
# the diary answers through the link's entry. The panel does not go dark in a script, so its table of
# wakes is empty; tests/usage/idle.c has those
if(CONFIG_JANUS_USAGE)
    set(usage_flash ${CMAKE_BINARY_DIR}/qemu_usage.flash.bin)
    add_test(NAME qemu_usage COMMAND ${bridge} --script ${janus_root}/tests/scripts/usage.bridge
             --flash ${usage_flash} ${fw})
    set_tests_properties(qemu_usage PROPERTIES
        FIXTURES_REQUIRED qemu_flash_files
        TIMEOUT 60
        PASS_REGULAR_EXPRESSION
            "version=1 [^\n]* sources=panel[+][^\n]*frames[^\n]*\n.*\nrate,0,[1-9][0-9]+\nbuild,0,[0-9][^\n]*\n.*thread,[0-9]+,gui\n.*app,[0-9]+,face\napp,[0-9]+,launcher\napp,[0-9]+,preferences\n.*hour,app,[^\n]*\n0,[0-9]+,1,[1-9][^\n]*\n0,[0-9]+,2,[1-9][^\n]*\n0,[0-9]+,1,[1-9][^\n]*\nhour,thread,kcycles,dark_kcycles\n.*hour,source,deep,idle\n.*usage done"
        FAIL_REGULAR_EXPRESSION
            "usage: error|unknown command|bad arguments|cannot|bridge: QEMU exited|ZEPHYR FATAL ERROR")
endif()

# Recorded movement gives the same steps and gestures here as the same files built for the host,
# which tools/webota/replay.mjs compares a watch with
if(CONFIG_JANUS_MOTION_REPLAY)
    add_test(NAME qemu_replay
             COMMAND node ${janus_root}/tests/scripts/replay.mjs ${CMAKE_BINARY_DIR})
    set_tests_properties(qemu_replay PROPERTIES
        TIMEOUT 180
        PASS_REGULAR_EXPRESSION "replay: the same")
endif()

# A replay recorded into the flash, over a power cut, exported and replayed on the host. The flash
# outside the recorder's window stays as it was.
if(CONFIG_JANUS_MOTION_REPLAY AND CONFIG_JANUS_RECORD_DAY)
    add_test(NAME qemu_record
             COMMAND node ${janus_root}/tests/scripts/record.mjs ${CMAKE_BINARY_DIR}
                     ${PYTHON_EXECUTABLE})
    set_tests_properties(qemu_record PROPERTIES
        TIMEOUT 300
        PASS_REGULAR_EXPRESSION "record: the same")
endif()

# A recording of light and movement, replayed, recorded by the watch and fetched, is the same one
if(CONFIG_JANUS_MOTION_REPLAY AND CONFIG_JANUS_PULSE_RECORD)
    add_test(NAME qemu_pulse
             COMMAND node ${janus_root}/tests/scripts/pulse.mjs ${CMAKE_BINARY_DIR})
    set_tests_properties(qemu_pulse PROPERTIES
        TIMEOUT 300
        PASS_REGULAR_EXPRESSION "pulse: the same")
endif()

add_test(NAME qemu_face_pick_cancel
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/face_pick_cancel.bridge
                 --flash ${face_pick_cancel_flash} ${fw})
set_tests_properties(qemu_face_pick_cancel PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION
        "face/watchface: name=modular.*layers: root picker\n.*crown press: picker taken\n.*layers: root\n.*face/watchface: name=modular.*bridge done"
    FAIL_REGULAR_EXPRESSION
        "No memory|cannot|does not|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering")

add_test(NAME qemu_lang_switch
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/lang_switch.bridge
                 --flash ${lang_switch_flash} ${fw})
set_tests_properties(qemu_lang_switch PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    FIXTURES_SETUP lang_switch_frames
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION
        "settings/locale_set: status=0.*picker: 2 faces.*shot: lang_zh_picker.png, [1-9][0-9]+ lit pixels.*crown press: picker taken\n.*power: menu open.*\"周二\".*\"11月3日\".*shot: lang_zh_power.png, [1-9][0-9]+ lit pixels.*settings/locale_set: status=0.*picker: 2 faces.*shot: lang_en_picker.png, [1-9][0-9]+ lit pixels.*crown press: picker taken\n.*power: menu open.*\"Tue\".*\"Nov 3\".*shot: lang_en_power.png, [1-9][0-9]+ lit pixels.*bridge done"
    FAIL_REGULAR_EXPRESSION
        "No memory|cannot|does not|<err> gui:|<err> wm:|is in no face of|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering")
add_test(NAME qemu_lang_switch_picker_diff
         COMMAND ${CMAKE_COMMAND} -E compare_files lang_zh_picker.png lang_en_picker.png)
set_tests_properties(qemu_lang_switch_picker_diff PROPERTIES
    FIXTURES_REQUIRED lang_switch_frames
    WILL_FAIL TRUE)
add_test(NAME qemu_lang_switch_power_diff
         COMMAND ${CMAKE_COMMAND} -E compare_files lang_zh_power.png lang_en_power.png)
set_tests_properties(qemu_lang_switch_power_diff PROPERTIES
    FIXTURES_REQUIRED lang_switch_frames
    WILL_FAIL TRUE)

# What the default face says of the steps and the battery, or that there is nothing to say
# The ring is at the right of the screen: pixels of its left side, of where it starts, of its right
# side and of its foot
math(EXPR ring_left "${screen_w} - 131")
math(EXPR ring_start "${screen_w} - 59")
math(EXPR ring_right "${screen_w} - 29")
math(EXPR ring_foot "${screen_w} - 80")
string(CONCAT check_face_data
    "steps=8432 goal=10000.*face some\n.*\"8,432\".*\"Goal 10,000\".*\"86\""
    ".*pixel 50 404: F8D408\n.*pixel 236 404: 383838\n.*pixel ${ring_left} 372: 30D058\n"
    ".*face saver\n.*\"8,432\".*\"86\".*pixel ${ring_left} 372: 30D058\n"
    ".*face goal\n.*\"12,345\".*\"Goal reached\".*pixel 236 404: F8D408\n"
    ".*face low zh\n.*\"12,345\".*\"目标 20,000\".*\"15\""
    ".*pixel ${ring_start} 326: F8D408\n.*pixel ${ring_right} 372: 282828\n"
    ".*face charging zh\n.*\"20,000\".*\"目标达成\".*\"64\""
    ".*pixel ${ring_foot} 423: 30D058\n.*pixel ${ring_left} 372: 282828\n"
    ".*face zero zh\n.*\"0\".*\"目标 8,000\".*\"100\".*pixel 50 404: 383838\n"
    ".*face none zh\n.*\"—\".*\"步数\""
    ".*face none\n.*\"—\".*\"Steps\".*pixel 50 404: 383838\n.*bridge done")
add_test(NAME qemu_face_data
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/face_data.bridge
                 --flash ${face_data_flash} ${fw})
set_tests_properties(qemu_face_data PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files
    TIMEOUT 90
    PASS_REGULAR_EXPRESSION "${check_face_data}"
    FAIL_REGULAR_EXPRESSION
        "cannot|did not come|<err> gui:|<err> wm:|is in no face of|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering")

# A readable filesystem with the default face XML missing must also recover.
janus_sys_variant(bad_face EXCLUDE "^faces/modular/face\\.xml$")
add_test(NAME qemu_sys_bad_face
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/sys_broken.bridge
                 --sys-img ${CMAKE_BINARY_DIR}/sys-bad_face.img --flash ${bad_face_flash} ${fw})
set_tests_properties(qemu_sys_bad_face PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files TIMEOUT 60
    PASS_REGULAR_EXPRESSION "the watch face page does not load, showing the recovery screen.*System files damaged.*bridge done"
    FAIL_REGULAR_EXPRESSION "/sys is not mounted|ZEPHYR FATAL ERROR|bridge: QEMU exited")

# Without the resource editor, as a release: the resources a build with it left on /user, those of
# JanusOS a034f902, are passed over, and neither the start nor the confirmation is the worse for
# them (user_files.py)
if(NOT CONFIG_JANUS_RESOURCE_OVERRIDES)
    dt_nodelabel(old_user_part NODELABEL user_partition)
    dt_nodelabel(old_user_fs NODELABEL user_fs)
    dt_nodelabel(old_record_part NODELABEL boot_record_partition)
    dt_reg_addr(old_record PATH ${old_record_part})
    dt_reg_addr(old_user_at PATH ${old_user_part})
    dt_reg_size(old_user_size PATH ${old_user_part})
    string(REGEX REPLACE "/partitions/[^/]+$" "" old_user_flash ${old_user_part})
    dt_prop(old_user_block PATH ${old_user_flash} PROPERTY erase-block-size)
    foreach(prop read-size prog-size cache-size lookahead-size block-cycles)
        string(REPLACE "-" "_" var ${prop})
        dt_prop(old_user_${var} PATH ${old_user_fs} PROPERTY ${prop})
    endforeach()
    add_test(NAME qemu_user_files
             COMMAND ${PYTHON_EXECUTABLE} -I ${janus_root}/tests/scripts/user_files.py
                     --bridge ${bridge} --program ${fw} --tables ${CMAKE_BINARY_DIR}
                     --out ${CMAKE_BINARY_DIR}/user_files
                     --record ${old_record}
                     --user ${old_user_at}
                     --size ${old_user_size}
                     --block ${old_user_block}
                     --read ${old_user_read_size}
                     --prog ${old_user_prog_size}
                     --cache ${old_user_cache_size}
                     --lookahead ${old_user_lookahead_size}
                     --block-cycles ${old_user_block_cycles})
    set_tests_properties(qemu_user_files PROPERTIES
        TIMEOUT 300
        PASS_REGULAR_EXPRESSION "user_files: passed"
        FAIL_REGULAR_EXPRESSION "FAILED|Traceback")
endif()

# The staging budget used to its last byte. The heap has room beside that: the watch's is 6.6 MB, and
# here not as many as 6 are ever used. What does not fit is told, does not open, and opens later
math(EXPR budget "${CONFIG_JANUS_PRELOAD_KB} * 1024")
set(settings_page "layers: root launcher launched app\n.*foreground: preferences\n.*pm: depth 3\n")
set(heap_room "mem: heap at [^\n]* bytes used, [1-5][0-9][0-9][0-9][0-9][0-9][0-9] at most\n")
set(check_full "staging full\n.*staging: used=${budget} peak=${budget} budget=${budget} .*stats.used=${budget} .OK.\n.*${heap_room}")
string(APPEND check_full ".*staging language\n.*settings/locale_set: status=0\n.*control center closed\n.*control: no page control\n.*control center given up\n.*${settings_page}")
string(APPEND check_full ".*cannot open page time: staging budget exceeded\n.*crown press: app taken\n.*cannot open page root: staging budget exceeded\n.*layers: root launcher\n.*foreground: none\n")
string(APPEND check_full ".*staging room\n.*layers: root launcher\n.*layers: root launcher launched\n.*foreground: steps\n.*control center opens after [0-9]+ ms\n.*${settings_page}.*stats.used=[0-9]+ .OK.\n")
string(APPEND check_full ".*staging cover\n.*control center opens after [0-9]+ ms\n.*staging: held.*${heap_room}.*control center closed\n.*foreground: music\n.*${heap_room}.*staging done")
add_test(NAME qemu_staging_full
         COMMAND ${bridge} --script ${janus_root}/tests/scripts/staging_full.bridge
                 --flash ${staging_full_flash} ${fw})
set_tests_properties(qemu_staging_full PROPERTIES
    FIXTURES_REQUIRED qemu_flash_files TIMEOUT 120
    PASS_REGULAR_EXPRESSION "${check_full}"
    FAIL_REGULAR_EXPRESSION
        "unknown command|bad arguments|cannot be held|MISMATCH|does not build|did not come|no picture of cover|bridge: QEMU exited|ZEPHYR FATAL ERROR|stopped answering")

# The first start after an install, with /user formatted while the watch face is up: every page of
# Settings opens then, and the power menu, in each language, with no font and no language pack staged
# twice (first_start.py). A RAM image confirms nothing and formats nothing
if(NOT JANUS_RAM_IMAGE)
    dt_nodelabel(first_record_part NODELABEL boot_record_partition)
    dt_reg_addr(first_record PATH ${first_record_part})
    foreach(lang en zh)
        add_test(NAME qemu_first_start_${lang}
                 COMMAND ${PYTHON_EXECUTABLE} -I ${janus_root}/tests/scripts/first_start.py
                         --bridge ${bridge} --program ${fw} --tables ${CMAKE_BINARY_DIR}
                         --out ${CMAKE_BINARY_DIR}/first_start --record ${first_record} ${lang})
        set_tests_properties(qemu_first_start_${lang} PROPERTIES
            TIMEOUT 300
            PASS_REGULAR_EXPRESSION "first_start: passed"
            FAIL_REGULAR_EXPRESSION "FAILED|Traceback")
    endforeach()
    # How much of the NAND it takes to open a page, the first time and again, in each language: the
    # outlines of its text are read before, once for all pages (page_reads.py). A RAM image has no
    # /sys to read them from
    add_test(NAME qemu_page_reads
             COMMAND ${PYTHON_EXECUTABLE} -I ${janus_root}/tests/scripts/page_reads.py
                     --bridge ${bridge} --program ${fw} --out ${CMAKE_BINARY_DIR}/page_reads)
    set_tests_properties(qemu_page_reads PROPERTIES
        TIMEOUT 300
        PASS_REGULAR_EXPRESSION "page_reads: passed"
        FAIL_REGULAR_EXPRESSION "FAILED|Traceback")
endif()

# The RAM image's volatile volume (main/ram_image.cmake) over a readable /sys of another version:
# its fonts/ holds a loose font file, as before the font families, and a family whose description
# this version cannot read, no stack, styles, page or face. The seed is written in full before the
# watch face loads its pages and fonts from /user alone.
if(JANUS_RAM_IMAGE)
    set(ram_image_sys ${CMAKE_BINARY_DIR}/ram_image_sys)
    file(COPY ${janus_root}/assets/fonts/instrument-sans/InstrumentSans-w400.ttf
         DESTINATION ${ram_image_sys})
    file(WRITE ${ram_image_sys}/another/family.txt "of = another version\n")
    janus_sys_variant(ram_image_legacy EXCLUDE "." BASE ${ram_image_sys} DEST fonts
                      FILES InstrumentSans-w400.ttf another/family.txt)
    set(check_ram_image "bridge: [^\n]*sys-ram_image_legacy.img put into [^\n]*qemu_ram_image.flash.bin\n")
    string(APPEND check_ram_image ".*volatile user volume ready \\(${ram_image_seed_count} files\\)\n")
    string(APPEND check_ram_image ".*layers: root\nroot: \\[face\\][^\n]*\nforeground: none\n")
    string(APPEND check_ram_image ".*lv_label [^\n]*\"10:09\".*bridge done")
    add_test(NAME qemu_ram_image
             COMMAND ${bridge} --script ${janus_root}/tests/scripts/smoke.bridge
                     --sys-img ${CMAKE_BINARY_DIR}/sys-ram_image_legacy.img
                     --flash ${ram_image_flash} ${fw})
    set_tests_properties(qemu_ram_image PROPERTIES
        FIXTURES_REQUIRED qemu_flash_files TIMEOUT 60
        PASS_REGULAR_EXPRESSION "${check_ram_image}"
        FAIL_REGULAR_EXPRESSION
            "recovery screen|System files damaged|volatile resources unavailable|cannot|does not|did not|unknown font family|font catalog|required key or file missing|<err> |unknown command|bad arguments|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering")

    # The same volume in Chinese and in English (ram_image_text.bridge): the face, the launcher,
    # the power menu and the face picker, Chinese drawn from the cut family, no glyph missing in
    # either language (a missing one is also logged: "is in no face of"). The face's date and
    # weekday are where and as large as in the main build with the whole family on /sys: 37 px
    # high is the line of Instrument Sans and Noto Sans SC at 26 px, 31 px Instrument Sans
    # alone's. tree lists the face's screen only, not the system layers over it.
    set(check_ram_image_text "volatile user volume ready \\(${ram_image_seed_count} files\\)\n")
    foreach(lang zh en)
        string(APPEND check_ram_image_text ".*settings/locale_set: status=0\n")
        if(lang STREQUAL "zh")
            string(APPEND check_ram_image_text
                   ".*lv_label \\[34,30 52x37\\] \"周二\"\n *lv_label \\[91,30 87x37\\] \"11月3日\"\n")
        else()
            string(APPEND check_ram_image_text
                   ".*lv_label \\[34,30 46x37\\] \"Tue\"\n *lv_label \\[85,30 68x37\\] \"Nov 3\"\n")
        endif()
        string(APPEND check_ram_image_text ".*layers: root launcher\n.*power: menu open\n")
        string(APPEND check_ram_image_text ".*picker: 2 faces\n.*mem: faces: [^\n]* 0 missing\n")
    endforeach()
    string(APPEND check_ram_image_text ".*bridge done")
    add_test(NAME qemu_ram_image_text
             COMMAND ${bridge} --script ${janus_root}/tests/scripts/ram_image_text.bridge
                     --sys-img ${CMAKE_BINARY_DIR}/sys-ram_image_legacy.img
                     --flash ${ram_image_text_flash} ${fw})
    set_tests_properties(qemu_ram_image_text PROPERTIES
        FIXTURES_REQUIRED qemu_flash_files TIMEOUT 120
        PASS_REGULAR_EXPRESSION "${check_ram_image_text}"
        FAIL_REGULAR_EXPRESSION
            "is in no face of|recovery screen|System files damaged|volatile resources unavailable|cannot|does not|did not|unknown font family|font catalog|required key or file missing|<err> |unknown command|bad arguments|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering")

    dt_nodelabel(ram_sys_part NODELABEL sys_partition)
    dt_nodelabel(ram_sys_fs NODELABEL sys_fs)
    if(NOT ram_sys_part OR NOT ram_sys_fs)
        message(FATAL_ERROR "ram_image_seed requires sys_partition and sys_fs in the devicetree")
    endif()
    dt_reg_size(ram_sys_size PATH ${ram_sys_part})
    string(REGEX REPLACE "/partitions/[^/]+$" "" ram_sys_flash ${ram_sys_part})
    dt_prop(ram_sys_block PATH ${ram_sys_flash} PROPERTY erase-block-size)
    foreach(prop read-size prog-size cache-size lookahead-size block-cycles)
        string(REPLACE "-" "_" var ${prop})
        dt_prop(ram_sys_${var} PATH ${ram_sys_fs} PROPERTY ${prop})
    endforeach()
    add_test(NAME ram_image_seed
             COMMAND ${PYTHON_EXECUTABLE} -I ${janus_root}/tests/scripts/ram_image_seed.py
                     --sys-img ${CMAKE_BINARY_DIR}/sys.img
                     --manifest ${CMAKE_BINARY_DIR}/user_seed/manifest.txt
                     --size ${ram_sys_size}
                     --block ${ram_sys_block}
                     --read ${ram_sys_read_size}
                     --prog ${ram_sys_prog_size}
                     --cache ${ram_sys_cache_size}
                     --lookahead ${ram_sys_lookahead_size}
                     --block-cycles ${ram_sys_block_cycles}
                     "--skip-fonts=${JANUS_RAM_IMAGE_SKIP_FONTS}"
                     "--subset-fonts=${JANUS_RAM_IMAGE_SUBSET_FONTS}")
    set_tests_properties(ram_image_seed PROPERTIES TIMEOUT 30)

    # The image as JBM loads it, on a flash with nothing it could use and beside a JanusOS on trial:
    # it comes up, and the flash stays byte for byte what it was. Both programs keep what a watch
    # does over a reset, by jbm/boards/mps2_chain.overlay, and JBM is built with mps2_chain.conf
    set(JANUS_RAM_IMAGE_JBM_BUILD "" CACHE PATH
        "Build directory of a JBM that starts programs from RAM, for the tests of the RAM image")
    dt_nodelabel(ram_state NODELABEL boot_state)
    dt_nodelabel(ram_handoff NODELABEL boot_handoff)
    if(JANUS_RAM_IMAGE_JBM_BUILD AND ram_state AND ram_handoff)
        set(ram_at "")
        foreach(label ftab ftab_backup crash log code_a jbm_a boot_record sys device_info user)
            dt_nodelabel(ram_part NODELABEL ${label}_partition)
            dt_reg_addr(ram_part_at PATH ${ram_part})
            list(APPEND ram_at ${ram_part_at})
            if(label STREQUAL "boot_record")
                set(ram_record ${ram_part_at})
            endif()
        endforeach()
        foreach(case blank foreign read_only no_size installed)
            add_test(NAME qemu_ram_image_${case}
                     COMMAND ${PYTHON_EXECUTABLE} -I ${janus_root}/tests/scripts/ram_image.py
                             --bridge ${bridge}
                             --jbm ${JANUS_RAM_IMAGE_JBM_BUILD}/zephyr/zephyr.elf --image ${fw}
                             --out ${CMAKE_BINARY_DIR}/ram_image --record ${ram_record}
                             ${case} --at ${ram_at})
            set_tests_properties(qemu_ram_image_${case} PROPERTIES
                TIMEOUT 300
                PASS_REGULAR_EXPRESSION "ram_image: ${case} passed"
                FAIL_REGULAR_EXPRESSION "FAILED|Traceback")
        endforeach()
    else()
        message(STATUS "RAM image: no JANUS_RAM_IMAGE_JBM_BUILD, or no retained memory "
                       "(jbm/boards/mps2_chain.overlay): no tests with a JBM")
    endif()

    # The volume starts empty at each boot, has a size of its own and covers a /sys that is broken
    # or without its face: the tests of what /user keeps, of its size and of such a /sys are the
    # main build's
    set_tests_properties(qemu_user_kept_first qemu_user_kept qemu_nand_cut
                         qemu_face_full_first qemu_face_full qemu_sys_bad_face
                         qemu_sys_broken_first qemu_sys_broken_mended qemu_sys_marker_new
                         qemu_sys_broken qemu_sim_page
                         qemu_settings_about qemu_settings_about_woken qemu_settings_about_back
                         qemu_settings_about_general
                         PROPERTIES DISABLED TRUE)
endif()
