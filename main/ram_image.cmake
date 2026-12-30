# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Mirror every declared system file into the RAM image's volatile /user, as janus_sys_generate()
# puts it on /sys, so that the image runs whatever is in the flash, an older /sys, a foreign one or
# none (docs/development/ram-image.md). The font families named in
# JANUS_RAM_IMAGE_SUBSET_FONTS go in under their own names, each file cut down to the code points
# the system's text can show (tools/gen_font_subset.py) and described from the cut files; those
# named in JANUS_RAM_IMAGE_SKIP_FONTS stay out, and so do their mappings in the volume's own copy
# of fonts/stack.txt. Configuration rejects a seed whose estimate exceeds three quarters of the
# volume; run with -P, this file checks the bytes the build actually embeds against the same
# limit.

if(CMAKE_SCRIPT_MODE_FILE)
    # Build time: MANIFEST has a line "<path in /user>|<file>" for each seed, generated files
    # included
    foreach(var MANIFEST ESTIMATE LIMIT VOLUME STAMP)
        if(NOT DEFINED ${var})
            message(FATAL_ERROR "ram_image.cmake: ${var} not given")
        endif()
    endforeach()
    file(STRINGS "${MANIFEST}" items)
    set(count 0)
    set(bytes 0)
    foreach(item IN LISTS items)
        string(REGEX REPLACE "^[^|]*[|]" "" payload "${item}")
        file(SIZE "${payload}" size)
        math(EXPR bytes "${bytes} + ${size}")
        math(EXPR count "${count} + 1")
    endforeach()
    set(report "${count} files, ${bytes} bytes (estimate ${ESTIMATE}, limit ${LIMIT} of ${VOLUME})")
    if(bytes GREATER LIMIT)
        message(FATAL_ERROR "The volatile /user seed does not fit: ${report}")
    endif()
    message(STATUS "Volatile /user seed: ${report}")
    file(WRITE "${STAMP}" "${report}\n")
    return()
endif()

set(JANUS_RAM_IMAGE_SUBSET_FONTS "noto-sans-sc" CACHE STRING
    "Font family IDs, separated by semicolons, cut to the system's text in the volatile volume")
set(JANUS_RAM_IMAGE_SKIP_FONTS "" CACHE STRING
    "Font family IDs, separated by semicolons, left out of the volatile user volume")

# The family IDs of the list in variable var, each once and each one of families, into out
function(janus_ram_image_families var families out)
    set(ids "")
    foreach(id IN LISTS ${var})
        string(LENGTH "${id}" length)
        if(NOT id MATCHES "^[a-z0-9][a-z0-9-]*$" OR length GREATER 31 OR
           NOT id IN_LIST families)
            message(FATAL_ERROR "${var}: \"${id}\" is no declared font family")
        endif()
        list(APPEND ids "${id}")
    endforeach()
    list(REMOVE_DUPLICATES ids)
    set(${out} "${ids}" PARENT_SCOPE)
endfunction()

# Cut the family in folder for the volume into cut, with its family.txt described from the cut
# files by the generator /sys uses; the files the cut read go to inputs_var, for configuring
# again when one changes. Runs at configuration, so that the estimate has the real sizes.
function(janus_ram_image_cut id folder cut inputs_var)
    set(tools "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools")
    execute_process(
        COMMAND ${PYTHON_EXECUTABLE} -I ${tools}/gen_font_subset.py --out ${cut}
                --depends ${cut}.depends ${folder}
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_STRIP_TRAILING_WHITESPACE)
    if(rc)
        message(FATAL_ERROR "JANUS_RAM_IMAGE_SUBSET_FONTS: cannot cut ${id}: ${err}")
    endif()
    message(STATUS "Volatile /user seed: ${out}")
    execute_process(
        COMMAND ${PYTHON_EXECUTABLE} -I ${tools}/gen_font_family.py --out ${cut}.family ${cut}
        RESULT_VARIABLE rc ERROR_VARIABLE err ERROR_STRIP_TRAILING_WHITESPACE)
    if(rc)
        message(FATAL_ERROR "JANUS_RAM_IMAGE_SUBSET_FONTS: cannot describe the cut ${id}: ${err}")
    endif()
    file(COPY_FILE "${cut}.family" "${cut}/family.txt" ONLY_IF_DIFFERENT)
    file(REMOVE "${cut}.family")
    file(STRINGS "${cut}.depends" read)
    set(${inputs_var} ${read} PARENT_SCOPE)
endfunction()

# The default of the int symbol name in gui/Kconfig, into out: its value in a build that does
# not set it, as production images do not, written there and nowhere else
function(janus_ram_image_kconfig_default name out)
    set(kconfig "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../gui/Kconfig")
    file(STRINGS "${kconfig}" lines REGEX "^[ \t]*(menu)?config[ \t]|^[ \t]+default[ \t]")
    set(in FALSE)
    foreach(line IN LISTS lines)
        if(line MATCHES "^[ \t]*(menu)?config[ \t]+([A-Za-z0-9_]+)")
            if(in)
                break()
            endif()
            if(CMAKE_MATCH_2 STREQUAL name)
                set(in TRUE)
            endif()
        elseif(in AND line MATCHES "^[ \t]+default[ \t]+([0-9]+)[ \t]*$")
            set(${out} ${CMAKE_MATCH_1} PARENT_SCOPE)
            return()
        endif()
    endforeach()
    message(FATAL_ERROR "The volatile volume needs the default of ${name} in ${kconfig}, an "
                        "unconditional \"default <number>\"")
endfunction()

# The volume's fonts/stack.txt, read from source into out: the system's, without the script
# mappings to the families of skip, as the catalog rejects a mapping to a family it does not
# have. The mappings left out go to dropped_var.
function(janus_ram_image_stack source skip out dropped_var)
    file(READ "${source}" text)
    set(kept "")
    set(dropped "")
    string(LENGTH "${text}" left)
    while(left GREATER 0)
        string(FIND "${text}" "\n" nl)
        if(nl EQUAL -1)
            set(line "${text}")
            set(eol "")
            set(text "")
        else()
            string(SUBSTRING "${text}" 0 ${nl} line)
            math(EXPR next "${nl} + 1")
            string(SUBSTRING "${text}" ${next} -1 text)
            set(eol "\n")
        endif()
        string(LENGTH "${text}" left)
        if(line MATCHES "^[ \t\r]*script[.]([A-Za-z0-9]+)[ \t\r]*=[ \t\r]*([a-z0-9-]+)[ \t\r]*$")
            if(CMAKE_MATCH_2 IN_LIST skip)
                list(APPEND dropped "script.${CMAKE_MATCH_1}")
                continue()
            endif()
        endif()
        string(APPEND kept "${line}${eol}")
    endwhile()
    set(${out} "${kept}" PARENT_SCOPE)
    set(${dropped_var} "${dropped}" PARENT_SCOPE)
endfunction()

# Write text to file only when it changes, so that an unchanged seed builds nothing again
function(janus_ram_image_write file text)
    file(WRITE "${file}.tmp" "${text}")
    file(COPY_FILE "${file}.tmp" "${file}" ONLY_IF_DIFFERENT)
    file(REMOVE "${file}.tmp")
endfunction()

# Plan every seed, check the estimate, then embed the files and check the final bytes at build
# time. The number of files goes to ram_image_seed_count, for the tests.
function(janus_ram_image_seed)
    # The volume and its backing: the partition fills the simulated flash (ram_image.overlay)
    dt_nodelabel(volume_node NODELABEL user_ram)
    dt_nodelabel(backing_node NODELABEL user_ram_flash)
    if(NOT volume_node OR NOT backing_node)
        message(FATAL_ERROR "The volatile volume needs main/ram_image.overlay")
    endif()
    dt_reg_size(volume PATH ${volume_node})
    dt_reg_size(backing PATH ${backing_node}/flash@0)
    if(NOT volume OR NOT backing)
        message(FATAL_ERROR "The volatile volume has no size in the devicetree")
    endif()
    # The devicetree's numbers may be hexadecimal
    math(EXPR volume "${volume}")
    math(EXPR backing "${backing}")
    if(NOT volume EQUAL backing)
        message(FATAL_ERROR "The volatile partition (${volume}) must fill its flash (${backing})")
    endif()
    math(EXPR limit "${volume} * 3 / 4")
    # The seed takes the converted files of the /sys image's build (cmake/janus_sys.cmake)
    dt_nodelabel(sys_part NODELABEL sys_partition)
    dt_nodelabel(sys_fs NODELABEL sys_fs)
    if(NOT sys_part OR NOT sys_fs)
        message(FATAL_ERROR "The volatile volume needs the generated files of a /sys image")
    endif()
    set(converted "${CMAKE_BINARY_DIR}/sys_files")
    # Bytes kept for a family description, generated after configuration. The largest there is has
    # 1 KB; the build checks what it makes
    set(family_reserve 8192)
    # and for a text file the build makes, lang/index.txt: the most the page reader reads of a
    # Repeat's source (UI_REPEAT_BYTES, gui/loader/source/ui.h)
    set(source_reserve 4096)

    get_property(entries GLOBAL PROPERTY janus_sys_files)
    list(SORT entries)
    set(families "")
    foreach(entry IN LISTS entries)
        if(entry MATCHES "^fonts/([^/|]+)/family[.]in[|]")
            list(APPEND families "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    janus_ram_image_families(JANUS_RAM_IMAGE_SKIP_FONTS "${families}" skip)
    janus_ram_image_families(JANUS_RAM_IMAGE_SUBSET_FONTS "${families}" subset)
    foreach(id IN LISTS subset)
        if(id IN_LIST skip)
            message(FATAL_ERROR "JANUS_RAM_IMAGE_SKIP_FONTS and JANUS_RAM_IMAGE_SUBSET_FONTS both "
                                "name ${id}: a family is either left out or cut down, so take it "
                                "out of one of them")
        endif()
    endforeach()
    set(seed_dir "${CMAKE_CURRENT_BINARY_DIR}/user_seed")
    # A cut needs fontTools, which only this part of the build does (tools/setup.sh pins it)
    if(subset)
        execute_process(COMMAND ${PYTHON_EXECUTABLE} -I -c "import fontTools.subset"
                        RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
        if(rc)
            message(FATAL_ERROR "JANUS_RAM_IMAGE_SUBSET_FONTS (${subset}) needs fontTools, which "
                                "${PYTHON_EXECUTABLE} cannot import: run tools/setup.sh, or set "
                                "JANUS_RAM_IMAGE_SUBSET_FONTS empty and leave the families out "
                                "with JANUS_RAM_IMAGE_SKIP_FONTS")
        endif()
    endif()
    # The cut families, at configuration so that the estimate has their sizes, and the files
    # each cut read
    set(cut_inputs "")
    foreach(entry IN LISTS entries)
        if(NOT entry MATCHES "^fonts/([^/|]+)/family[.]in[|](.*)$")
            continue()
        endif()
        set(id "${CMAKE_MATCH_1}")
        get_filename_component(folder "${CMAKE_MATCH_2}" DIRECTORY)
        if(id IN_LIST subset)
            janus_ram_image_cut(${id} "${folder}" "${seed_dir}/subset/${id}" read)
            list(APPEND cut_inputs ${read})
        endif()
    endforeach()
    # A font larger than the staging threshold is staged as its index, its outlines read on
    # demand, and a smaller one whole (CONFIG_JANUS_STAGE_FONT_KB, gui/Kconfig). ram_image.conf
    # lowers it for this build: each seeded font, cut or not, must be on the same side of it as
    # its original is of the default, so that it is staged as on /sys. The fonts staged whole
    # closest under it and staged as their index closest over it give its margins.
    if(NOT DEFINED CONFIG_JANUS_STAGE_FONT_KB)
        message(FATAL_ERROR "The volatile volume needs CONFIG_JANUS_STAGE_FONT_KB (gui/Kconfig)")
    endif()
    math(EXPR stage "${CONFIG_JANUS_STAGE_FONT_KB} * 1024")
    janus_ram_image_kconfig_default(JANUS_STAGE_FONT_KB production_stage)
    math(EXPR production_stage "${production_stage} * 1024")
    set(whole_max "")
    set(index_min "")

    # Each seed: its path in /user, the file the firmware gets and its size, known or reserved
    set(seed_paths "")
    set(seed_names "")
    set(payloads "")
    set(manifest_text "")
    set(inputs "")
    set(stack_text "")
    set(have_stack FALSE)
    set(dropped "")
    set(estimate 0)
    set(reserved 0)
    foreach(entry IN LISTS entries)
        string(REPLACE "|" ";" pair "${entry}")
        list(GET pair 0 path)
        list(GET pair 1 source)
        set(skipped FALSE)
        foreach(id IN LISTS skip)
            string(FIND "${path}" "fonts/${id}/" at)
            if(at EQUAL 0)
                set(skipped TRUE)
            endif()
        endforeach()
        if(skipped)
            continue()
        endif()
        # What the build makes is no input of the configuration: the files it is made from are
        set(made FALSE)
        string(FIND "${source}" "${converted}/" at)
        if(at EQUAL 0)
            set(made TRUE)
        else()
            list(APPEND inputs "${source}")
        endif()
        set(cut "")
        if(path MATCHES "^fonts/([^/]+)/")
            if(CMAKE_MATCH_1 IN_LIST subset)
                set(cut "${seed_dir}/subset/${CMAKE_MATCH_1}")
            endif()
        endif()
        if(cut AND path MATCHES "(^|/)family[.]in$")
            # Described from the cut files at configuration
            string(REGEX REPLACE "family[.]in$" "family.txt" path "${path}")
            set(payload "${cut}/family.txt")
            file(SIZE "${payload}" size)
        elseif(cut AND path MATCHES "[.]ttf$")
            get_filename_component(font "${path}" NAME)
            set(payload "${cut}/${font}")
            if(NOT EXISTS "${payload}")
                message(FATAL_ERROR "JANUS_RAM_IMAGE_SUBSET_FONTS: ${path} is not a file of its "
                                    "family.in, so it is not cut")
            endif()
            file(SIZE "${payload}" size)
        elseif(path MATCHES "[.]png$")
            # LVGL's RGB565A8 image: 3 bytes a pixel and a header, with room to spare
            string(REGEX REPLACE "[.]png$" ".bin" path "${path}")
            set(payload "${converted}/${path}")
            file(READ "${source}" head LIMIT 24 HEX)
            string(SUBSTRING "${head}" 0 16 signature)
            string(SUBSTRING "${head}" 24 8 chunk)
            if(NOT signature STREQUAL "89504e470d0a1a0a" OR NOT chunk STREQUAL "49484452")
                message(FATAL_ERROR "Cannot size ${source} for the volatile volume")
            endif()
            string(SUBSTRING "${head}" 32 8 width)
            string(SUBSTRING "${head}" 40 8 height)
            math(EXPR size "0x${width} * 0x${height} * 4 + 64")
            math(EXPR reserved "${reserved} + ${size}")
        elseif(path MATCHES "(^|/)family[.]in$")
            string(REGEX REPLACE "family[.]in$" "family.txt" path "${path}")
            set(payload "${converted}/${path}")
            set(size ${family_reserve})
            math(EXPR reserved "${reserved} + ${size}")
        elseif(path STREQUAL "fonts/stack.txt")
            set(payload "${seed_dir}/stack.txt")
            janus_ram_image_stack("${source}" "${skip}" stack_text dropped)
            set(have_stack TRUE)
            string(LENGTH "${stack_text}" size)
        elseif(made)
            set(payload "${source}")
            set(size ${source_reserve})
            math(EXPR reserved "${reserved} + ${size}")
        else()
            set(payload "${source}")
            file(SIZE "${source}" size)
        endif()
        if(path MATCHES "[.]ttf$")
            file(SIZE "${source}" original)
            set(here "whole")
            set(there "whole")
            if(size GREATER stage)
                set(here "as its index")
            endif()
            if(original GREATER production_stage)
                set(there "as its index")
            endif()
            if(NOT here STREQUAL there)
                message(FATAL_ERROR "${path} is ${size} bytes here and ${original} on /sys, so it "
                                    "would be staged ${here} with CONFIG_JANUS_STAGE_FONT_KB at "
                                    "${stage} bytes, but ${there} on /sys, where it is "
                                    "${production_stage}: change it in "
                                    "main/ram_image.conf")
            endif()
            if(here STREQUAL "whole" AND (NOT whole_max OR size GREATER whole_max))
                set(whole_max ${size})
                set(whole_path "${path}")
            elseif(NOT here STREQUAL "whole" AND (NOT index_min OR size LESS index_min))
                set(index_min ${size})
                set(index_path "${path}")
            endif()
        endif()
        string(MAKE_C_IDENTIFIER "seed_${path}" name)
        string(LENGTH "/user/${path}" length)
        if(name IN_LIST seed_names OR length GREATER 159 OR
           NOT path MATCHES "^[A-Za-z0-9_./-]+$" OR path MATCHES "(^|/)[.][.]?(/|$)|^/" OR
           payload MATCHES "[;|]")
            message(FATAL_ERROR "Invalid volatile resource name ${path}")
        endif()
        list(APPEND seed_paths "${path}")
        list(APPEND seed_names "${name}")
        list(APPEND payloads "${payload}")
        string(APPEND manifest_text "${path}|${payload}\n")
        math(EXPR estimate "${estimate} + ${size}")
    endforeach()
    list(LENGTH seed_paths count)
    if(NOT count)
        message(FATAL_ERROR "The volatile volume needs the declared system resources")
    endif()
    # A changed input configures again: new sizes, a new stack and a new estimate
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${inputs} ${cut_inputs})
    string(CONCAT report "${count} files, estimate ${estimate} bytes with ${reserved} reserved "
                         "for generated files, limit ${limit} of ${volume}")
    string(REPLACE ";" " " skip_text "${skip}")
    string(REPLACE ";" " " subset_text "${subset}")
    string(REPLACE ";" " " dropped_text "${dropped}")
    if(estimate GREATER limit)
        message(FATAL_ERROR "The volatile /user seed does not fit: ${report}; "
                            "cut font families: ${subset_text}; "
                            "skipped font families: ${skip_text}")
    endif()
    message(STATUS "Volatile /user seed: ${report}; cut font families: ${subset_text}; "
                   "skipped font families: ${skip_text}; "
                   "stack mappings left out: ${dropped_text}")
    set(margins "")
    if(whole_max)
        math(EXPR under "${stage} - ${whole_max}")
        string(APPEND margins "; the largest font staged whole, ${whole_path}, ${whole_max} "
                              "bytes, ${under} under it")
    endif()
    if(index_min)
        math(EXPR over "${index_min} - ${stage}")
        string(APPEND margins "; the smallest staged as its index, ${index_path}, ${index_min} "
                              "bytes, ${over} over it")
    endif()
    message(STATUS "Volatile /user seed: font staging threshold ${stage} bytes "
                   "(CONFIG_JANUS_STAGE_FONT_KB, ${production_stage} on /sys)${margins}")

    file(MAKE_DIRECTORY "${seed_dir}")
    if(have_stack)
        janus_ram_image_write("${seed_dir}/stack.txt" "${stack_text}")
    endif()
    set(seed_data "")
    set(seed_table "")
    foreach(path name payload IN ZIP_LISTS seed_paths seed_names payloads)
        generate_inc_file_for_target(app "${payload}" "${seed_dir}/${name}.inc")
        string(APPEND seed_data "static const unsigned char ${name}[] = {\n"
                                "#include \"${name}.inc\"\n};\n")
        string(APPEND seed_table "{\"/user/${path}\", ${name}, sizeof(${name})},\n")
    endforeach()
    file(CONFIGURE OUTPUT "${seed_dir}/resources.h"
         CONTENT "@seed_data@static const struct seed seeds[] = {\n@seed_table@};\n" @ONLY)
    set(manifest "${seed_dir}/manifest.txt")
    janus_ram_image_write("${manifest}" "${manifest_text}")
    set(stamp "${seed_dir}/size.txt")
    add_custom_command(OUTPUT "${stamp}"
        COMMAND ${CMAKE_COMMAND} -DMANIFEST=${manifest} -DESTIMATE=${estimate} -DLIMIT=${limit}
                -DVOLUME=${volume} -DSTAMP=${stamp} -P ${CMAKE_CURRENT_FUNCTION_LIST_FILE}
        DEPENDS ${payloads} ${manifest} ${CMAKE_CURRENT_FUNCTION_LIST_FILE}
        COMMENT "Checking the volatile /user seed"
        VERBATIM)
    add_custom_target(janus_ram_image_seed DEPENDS "${stamp}")
    add_dependencies(app janus_ram_image_seed)
    target_include_directories(app PRIVATE ${seed_dir})
    set(ram_image_seed_count ${count} PARENT_SCOPE)
endfunction()

janus_ram_image_seed()
target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/ram_image.c)
