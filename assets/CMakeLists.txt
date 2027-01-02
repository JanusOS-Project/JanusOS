# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Fonts, the system's language packs, the system pages and the built-in watch faces, put on /sys
# at fonts/, lang/, system/ and faces/, as they are. Each font family is a directory of its own,
# fonts/<family>/, with its files, its licence and family.txt, which the build makes from its
# family.in, and lang/index.txt, the list of the languages, is made from the packs
# (cmake/janus_sys.cmake). Each family's export.md, and material-symbols/icons.txt, the
# names and code points of the icon font's icons, stay here: they are for whoever makes the fonts
# or writes the icons.

janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}
                FILES fonts/stack.txt fonts/styles.txt
                      fonts/instrument-sans/family.in
                      fonts/instrument-sans/InstrumentSans-OFL.txt
                      fonts/instrument-sans/InstrumentSans-w400.ttf
                      fonts/instrument-sans/InstrumentSans-w400-tnum.ttf
                      fonts/instrument-sans/InstrumentSans-w550.ttf
                      fonts/instrument-sans/InstrumentSans-w600.ttf
                      fonts/instrument-sans/InstrumentSans-w600-tnum.ttf
                      fonts/noto-sans-sc/family.in
                      fonts/noto-sans-sc/NotoSansSC-OFL.txt
                      fonts/noto-sans-sc/NotoSansSC-w400-gb2312.ttf
                      fonts/noto-sans-sc/NotoSansSC-w500-gb2312.ttf
                      fonts/noto-sans-sc/NotoSansSC-w600-gb2312.ttf
                      fonts/material-symbols/family.in
                      fonts/material-symbols/MaterialSymbols-LICENSE.txt
                      fonts/material-symbols/MaterialSymbolsRounded-janus.ttf
                      lang/en.txt lang/zh.txt)

# The built-in watch faces, at faces/<name>/, each with its own language pack
janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}
                FILES faces/modular/face.txt faces/modular/face.xml
                      faces/modular/lang/en.txt faces/modular/lang/zh.txt
                      faces/minimal/face.txt faces/minimal/face.xml)

# The pages of the system's own screens that are not an app's: the watch face picker, the
# overlays, the system notice, and each system surface's in system/<surface>/
# (docs/architecture/system-surfaces.md)
janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}
                FILES system/face_picker.xml system/face_thumb.xml system/face_dot.xml
                      system/power.xml system/battery.xml system/notice.xml
                      system/pairing.xml system/locate.xml system/need.xml
                      system/alert_sat.xml system/alert_goal.xml system/signs.xml
                      system/control/home.xml system/control/quiet.xml
                      system/control/light.xml system/control/brightness.xml
                      system/preferences/root.xml system/preferences/health.xml
                      system/preferences/general.xml system/preferences/about.xml
                      system/preferences/datetime.xml system/preferences/date.xml
                      system/preferences/time.xml system/preferences/language.xml
                      system/preferences/phone.xml system/preferences/forget.xml
                      system/preferences/display.xml system/preferences/timeout.xml
                      system/preferences/vibration.xml system/preferences/quiet.xml
                      system/preferences/quiet_for.xml system/preferences/sit.xml
                      system/preferences/interval.xml system/preferences/daytime.xml
                      system/preferences/heart.xml
                      system/steps/root.xml system/breathe/root.xml
                      system/music/root.xml system/heart/root.xml)
