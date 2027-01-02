# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The gui's test.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# On top of them, the flash and littlefs, which mounts /sys as Zephyr starts, as tests/sys has
# them
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../sys/sys.conf)
# The flash and its partitions, /sys among them, as the firmware has them
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gui_test)

# test_xml.c paces and counts reads; test_fonts.c sees which thread closes a staged file
zephyr_link_libraries(-Wl,--wrap=fs_read -Wl,--wrap=fs_close)

target_sources(app PRIVATE
	main.c
	test_loop.c
	test_sys.c
	test_xml.c
	test_source.c
	test_bind.c
	test_text.c
	test_ticks.c
	test_jpeg.c
	test_elements.c
	test_wheel.c
	test_wrap.c
	test_fonts.c
	test_page_v2.c
	test_paint.c
	test_press.c
	test_shapes.c
	test_slider.c
	test_app_page.c
	test_app_events.c
	test_page_open.c
	test_frame.c
	test_trace.c
	test_rgb565.c
	test_blur.c
	test_follow.c
	test_honeycomb.c
	test_breath.c
	test_heart.c
	test_transition.c
	test_sheet.c
	test_still.c
	test_gesture.c
	test_pointer.c
	test_crown.c
	test_picker.c
	test_repeat.c
	test_indicator.c
	test_scroller.c
	test_scroll.c
	../common/check.c
	../common/exit.c
)
target_sources_ifdef(CONFIG_JANUS_PRELOAD_LEDGER app PRIVATE test_staging.c)
if(NOT CONFIG_JANUS_RESOURCE_OVERRIDES)
	target_sources(app PRIVATE test_sys_only.c)
endif()
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_gui janus_screen janus_datacenter janus_osal janus_lvgl)
# An LVGL assertion fails the test
include(${CMAKE_CURRENT_LIST_DIR}/../common/lvgl.cmake)
# The loader and the data bridge are private to the gui, but their checks are easier to make on
# them directly than through a page: which file fails, and when topics are subscribed to
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../gui)

# The test's own /sys, at their paths below sys/: the files drive S: reads back, the pages of
# the XML tests and a watch face's language packs; and TrueType fonts and an image (made a
# .bin), from LVGL's own
janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/sys FILES
	test/text.txt
	test/bytes.bin
	test/sub/a.txt
	test/xml/ok.xml
	test/xml/sample.xml
	# A page of an old version, which the reader rejects
	test/xml/v1.xml
	test/xml/v2.xml
	test/xml/controls.xml
	test/xml/caption.xml
	test/xml/bad_reference.xml
	test/xml/unknown_element.xml
	test/xml/bad_value.xml
	test/xml/no_subject.xml
	test/xml/no_callback.xml
	test/xml/bad_trigger.xml
	test/xml/broken.xml
	test/xml/bind.xml
	test/xml/app_tapp.xml
	test/xml/app_other.xml
	test/xml/app_tapp2.xml
	test/xml/po_ok.xml
	test/xml/po_no_page.xml
	test/xml/po_attr.xml
	test/xml/po_long.xml
	test/xml/po_longest.xml
	# close="true" (test_page_open.c)
	test/xml/pc_ok.xml
	test/xml/pc_page.xml
	test/xml/pc_label.xml
	test/xml/short_name.xml
	test/xml/ev_ok.xml
	test/xml/ev_long_name.xml
	test/xml/ev_long_data.xml
	test/xml/ev_trigger.xml
	test/xml/ev_no_name.xml
	test/xml/fonts.xml
	test/xml/no_font.xml
	test/xml/media.xml
	test/xml/text.xml
	test/xml/text_app.xml
	test/xml/text_bad.xml
	test/xml/widget.xml
	test/xml/widget_ext.xml
	test/xml/widget_bad.xml
	test/xml/font_list.xml
	test/xml/stream.xml
	test/xml/fonts_share_a.xml
	test/xml/fonts_share_b.xml
	test/xml/fonts_mixed.xml
	test/xml/wrap.xml
	test/xml/breath.xml
	test/xml/breath_bad.xml
	test/xml/heart.xml
	test/xml/heart_bad.xml
	apps/tapp/main.xml
	# Only the /user error check stages this page (test_source.c)
	apps/tuser/main.xml
	test/face/lang/en.txt
	test/face/lang/zh.txt
	# Pages of version 2: every form of font declaration, the root's default, two the catalog
	# cannot resolve, a Font and a text style of one name, roots that name their style or
	# font, a page with CJK text, and a face with a family of its own replacing a system family.
	# Built by the GUI (test_page_v2.c): Fonts by font=, spacing under a type scale of /user,
	# a root naming a Style or a Font, and a Use's component
	test/xml/v2_fonts.xml
	test/xml/v2_default.xml
	test/xml/v2_bad_style.xml
	test/xml/v2_bad_family.xml
	test/xml/v2_kinds.xml
	test/xml/v2_root_style.xml
	test/xml/v2_root_font.xml
	test/xml/v2_text.xml
	test/xml/v2_font_attr.xml
	test/xml/v2_spacing.xml
	test/xml/v2_default_style.xml
	test/xml/v2_default_font.xml
	test/xml/v2_use_child.xml
	test/xml/v2_use_parent.xml
	test/xml/v2_bad_file.xml
	# The focused state painted, from a Style and from an element (test_paint.c)
	test/xml/focused.xml
	test/xml/pressed.xml
	test/xml/press_size.xml
	# Fade, Marquee and Picture (test_elements.c)
	test/xml/elements.xml
	# The crown targets of a page (test_crown.c)
	test/xml/crown_scroll.xml
	test/xml/crown_step.xml
	test/xml/crown_row.xml
	test/xml/crown_snap.xml
	test/xml/crown_pickers.xml
	test/xml/crown_root.xml
	test/xml/crown_none.xml
	test/xml/crown_use_child.xml
	test/xml/crown_use_parent.xml
	# The haptic feedback of a turn (test_crown.c)
	test/xml/crown_haptic_none.xml
	test/xml/crown_haptic_every.xml
	test/xml/crown_haptic_pickers.xml
	# Range and wrapping Pickers (test_picker.c, test_crown.c)
	test/xml/crown_wrap.xml
	test/xml/wheel.xml
	test/xml/picker_range.xml
	test/xml/picker_range_no_max.xml
	test/xml/picker_range_str_max.xml
	# Repeated rows from a source, and string When: built by the GUI (test_repeat.c), staged
	# and failing on the worker (test_source.c) and in the ledger (test_staging.c)
	apps/tapp/repeat/languages.txt
	apps/tapp/repeat/many.txt
	test/xml/repeat.xml
	test/xml/repeat_unknown.xml
	test/xml/repeat_many.xml
	test/xml/repeat_missing.xml
	test/xml/when_int_text.xml
	# What scrolls, and its indicator: a list, a long one, a row, one that fits, what has an
	# indicator at all, and two at once (test_indicator.c, test_scroller.c)
	test/xml/indicator.xml
	test/xml/indicator_long.xml
	test/xml/indicator_row.xml
	test/xml/indicator_fits.xml
	test/xml/indicator_modes.xml
	test/xml/indicator_two.xml
	test/xml/scroller_stiff.xml
	test/xml/scroller_snap.xml
	test/xml/scroller_pages.xml
	# Values as shapes (test_shapes.c, test_slider.c)
	test/xml/shapes.xml
	test/xml/slider.xml
	test/xml/series_label.xml
	test/xml/series_text.xml
	test/xml/series_when.xml
	test/xml/series_gauge.xml
	test/xml/series_bars.xml
	test/xml/series_most.xml
	test/xml/series_mark.xml
	test/xml/series_from.xml
	test/xml/series_few.xml
	test/xml/spans.xml
	test/xml/series_none.xml
	faces/fontface/face.txt
	faces/fontface/face.xml
)
# The test's own copies of three system fonts, at fonts/test/<file>
set(fonts ${CMAKE_CURRENT_LIST_DIR}/../../assets/fonts)
# The face's family, a file of its own: the system's Instrument Sans at weight 550, as the
# face's family.in describes it. The font stays in assets/, with its license; the build copies
# it next to family.in, in the build directory, where janus_sys_files() generates family.txt
# from the two
set(face ${CMAKE_BINARY_DIR}/fontface/fonts/instrument-sans)
set(face_in ${CMAKE_CURRENT_SOURCE_DIR}/sys/faces/fontface/fonts/instrument-sans)
configure_file(${face_in}/family.in ${face}/family.in COPYONLY)
configure_file(${fonts}/instrument-sans/InstrumentSans-w550.ttf ${face}/InstrumentSans-w550.ttf COPYONLY)
janus_sys_files(BASE ${face} DEST faces/fontface/fonts/instrument-sans FILES
	family.in
	InstrumentSans-w550.ttf
)
janus_sys_files(BASE ${fonts}/noto-sans-sc DEST fonts/test FILES NotoSansSC-w500-gb2312.ttf)
janus_sys_files(BASE ${fonts}/instrument-sans DEST fonts/test FILES InstrumentSans-w400.ttf)
janus_sys_files(BASE ${fonts}/material-symbols DEST fonts/test FILES MaterialSymbolsRounded-janus.ttf)
if(CONFIG_JANUS_PRELOAD_LEDGER)
	janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/sys FILES
		test/xml/staging_about.xml
		test/xml/staging_datetime.xml
		test/xml/staging_mixed.xml
		test/xml/fonts_budget_idle.xml
		test/xml/fonts_budget_page.xml
		test/xml/fonts_budget_many.xml
	)
	janus_sys_files(BASE ${fonts} DEST fonts FILES noto-sans-sc/NotoSansSC-w500-gb2312.ttf
	                instrument-sans/InstrumentSans-w400.ttf)
endif()
set(lvgl ${ZEPHYR_LVGL_MODULE_DIR})
janus_sys_files(BASE ${lvgl}/scripts/generators/built_in_font DEST fonts/test FILES Montserrat-Medium.ttf
                DejaVuSans.ttf)
janus_sys_files(BASE ${lvgl}/examples/assets DEST images/test FILES img_star.png)
