# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The /sys partition: the system's read only resources, page XML, fonts and images, which the
# build makes a littlefs image of, sys.img, and the bridge puts into simulated flash before the
# firmware mounts it.

# janus_sys_files(BASE <dir> [DEST <dir in /sys>] FILES <file>...)
#
# Puts files into this build's /sys image, each at DEST/<its path below BASE>, or at its path
# below BASE without DEST. A .png is turned into LVGL's binary image format at build time, RGB565
# with an 8 bit alpha plane (LVGL's scripts/LVGLImage.py), and goes in as .bin. A font family's
# family.in is turned into its description, family.txt, by tools/gen_font_family.py from the
# .ttf files next to it, and goes in as family.txt; the build fails if the tool rejects the
# family. The same command writes the family's code points to coverage.txt at the same path
# below ${CMAKE_BINARY_DIR}/font_coverage, for the font check (tools/check/fonts.py), never into
# the image. A system language pack, lang/<code>.txt in /sys, goes in as it is, and with the first
# of them lang/index.txt, the list of the packs' codes and names, which tools/gen_lang_index.py
# makes of all of them at build time; the build fails if the tool rejects a pack, as one without
# lang.name. Any other file goes in as it is. Whoever has files for /sys calls it: apps/, assets/,
# each test. Every call adds to one list, made into the image once the whole build is configured,
# so that the calls of directories added later, the tests', count as well.
function(janus_sys_files)
    cmake_parse_arguments(ARG "" "BASE;DEST" "FILES" ${ARGN})
    if(NOT ARG_BASE)
        message(FATAL_ERROR "janus_sys_files: BASE is missing")
    endif()
    foreach(file ${ARG_FILES})
        get_filename_component(abs ${file} ABSOLUTE BASE_DIR ${ARG_BASE})
        file(RELATIVE_PATH rel ${ARG_BASE} ${abs})
        if(rel MATCHES "^\\.\\./")
            message(FATAL_ERROR "janus_sys_files: ${file} is not below ${ARG_BASE}")
        endif()
        if(ARG_DEST)
            set(rel ${ARG_DEST}/${rel})
        endif()
        if(rel STREQUAL "lang/index.txt")
            message(FATAL_ERROR "janus_sys_files: ${file}: the build makes lang/index.txt")
        endif()
        set_property(GLOBAL APPEND PROPERTY janus_sys_files "${rel}|${abs}")
        if(rel MATCHES "^lang/[^/]+\\.txt$")
            get_property(packs GLOBAL PROPERTY janus_sys_packs)
            if(NOT packs)
                set_property(GLOBAL APPEND PROPERTY janus_sys_files
                             "lang/index.txt|${CMAKE_BINARY_DIR}/sys_files/lang/index.txt")
            endif()
            set_property(GLOBAL APPEND PROPERTY janus_sys_packs "${abs}")
        endif()
    endforeach()
endfunction()

# janus_sys_variant(<name> [EXCLUDE <regex>] [BASE <dir> [DEST <dir in /sys>] FILES <file>...])
#
# A second image of /sys besides sys.img, ${CMAKE_BINARY_DIR}/sys-<name>.img: every file of
# janus_sys_files() but those whose path in /sys matches <regex>, and the FILES given here, put in
# as janus_sys_files() puts them but as they are, no .png; for the tests of an image a firmware
# cannot start from, or of one with more in it than the firmware's own. A simulator boots on it
# with the bridge option --sys-img FILE. <regex> is
# matched against the path a file has in /sys, a .png's being its .bin; one that matches no file
# fails the configuration, as a test of a missing file would otherwise test an image that is not
# missing anything. One of EXCLUDE and FILES is needed.
function(janus_sys_variant name)
    cmake_parse_arguments(ARG "" "EXCLUDE;BASE;DEST" "FILES" ${ARGN})
    if(NOT ARG_EXCLUDE AND NOT ARG_FILES)
        message(FATAL_ERROR "janus_sys_variant: EXCLUDE or FILES is missing")
    endif()
    if(ARG_FILES AND NOT ARG_BASE)
        message(FATAL_ERROR "janus_sys_variant: BASE is missing")
    endif()
    set_property(GLOBAL APPEND PROPERTY janus_sys_variants "${name}|${ARG_EXCLUDE}")
    foreach(file ${ARG_FILES})
        get_filename_component(abs ${file} ABSOLUTE BASE_DIR ${ARG_BASE})
        file(RELATIVE_PATH rel ${ARG_BASE} ${abs})
        if(rel MATCHES "^\\.\\./" OR rel MATCHES "\\.png$")
            message(FATAL_ERROR "janus_sys_variant: ${file} is not below ${ARG_BASE}, or a .png")
        endif()
        if(ARG_DEST)
            set(rel ${ARG_DEST}/${rel})
        endif()
        set_property(GLOBAL APPEND PROPERTY janus_sys_variant_${name} "${rel}=${abs}")
    endforeach()
endfunction()

# Where devicetree node <label> is, its path, in <var>; empty if there is none
function(janus_sys_node var label)
    dt_nodelabel(path NODELABEL ${label})
    if(NOT path)
        set(path "")
    endif()
    set(${var} ${path} PARENT_SCOPE)
endfunction()

# janus_sys_generate()
#
# Called by itself once the build is configured (DEFER). With a /sys partition in the
# devicetree, node sys_partition, and its file system, node sys_fs:
#   - ${CMAKE_BINARY_DIR}/sys.img, built with tools/mksys.py from every janus_sys_files(), with
#     the size of the partition and the littlefs numbers of sys_fs, so that both are only
#     written in the devicetree;
#   - ${CMAKE_BINARY_DIR}/sys_layout.h, where /sys is in the flash, for the host's C code
#     (ports/host/sysflash.c, through the mps2 bridge);
#   - on a board whose fake NAND is a file QEMU reads, ${CMAKE_BINARY_DIR}/flash.bin with the
#     image in it, built by ports/host's sysflash tool: twister runs QEMU there, without the
#     bridge.
# Each janus_sys_variant() makes another image the same way. Without the partition it does
# nothing. JANUS_SYS_BROKEN, a CMake variable, makes the flash's
# /sys erased instead, as one that cannot be mounted, for the tests of that case.
function(janus_sys_generate)
    # Run where the build is configured, not where this file is: the repository is found from it
    get_filename_component(JANUS_SYS_ROOT ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.. ABSOLUTE)
    janus_sys_node(part sys_partition)
    janus_sys_node(fs sys_fs)
    if(NOT part OR NOT fs)
        return()
    endif()
    dt_reg_addr(sys_off PATH ${part})
    dt_reg_size(sys_size PATH ${part})
    # The partition's flash, the soc-nv-flash node it is in, and that flash's size
    string(REGEX REPLACE "/partitions/[^/]+$" "" flash_node ${part})
    dt_reg_size(flash_size PATH ${flash_node})
    dt_prop(block PATH ${flash_node} PROPERTY erase-block-size)
    foreach(prop read-size prog-size cache-size lookahead-size block-cycles)
        string(REPLACE "-" "_" var ${prop})
        dt_prop(${var} PATH ${fs} PROPERTY ${prop})
    endforeach()

    set(img ${CMAKE_BINARY_DIR}/sys.img)
    set(conv ${CMAKE_BINARY_DIR}/sys_files)
    get_property(entries GLOBAL PROPERTY janus_sys_files)
    list(SORT entries)
    set(args "")
    set(deps "")
    foreach(entry ${entries})
        string(REPLACE "|" ";" pair "${entry}")
        list(GET pair 0 rel)
        list(GET pair 1 abs)
        if(rel MATCHES "\\.png$")
            string(REGEX REPLACE "\\.png$" ".bin" rel ${rel})
            get_filename_component(name ${rel} NAME_WE)
            get_filename_component(dir ${conv}/${rel} DIRECTORY)
            add_custom_command(OUTPUT ${conv}/${rel}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${dir}
                COMMAND ${PYTHON_EXECUTABLE} ${ZEPHYR_LVGL_MODULE_DIR}/scripts/LVGLImage.py
                        --ofmt BIN --cf RGB565A8 --compress NONE -o ${dir} --name ${name} ${abs}
                DEPENDS ${abs}
                COMMENT "Converting ${rel} for /sys")
            set(abs ${conv}/${rel})
        elseif(rel MATCHES "(^|/)family\\.in$")
            string(REGEX REPLACE "family\\.in$" "coverage.txt" coverage ${rel})
            set(coverage ${CMAKE_BINARY_DIR}/font_coverage/${coverage})
            string(REGEX REPLACE "family\\.in$" "family.txt" rel ${rel})
            get_filename_component(folder ${abs} DIRECTORY)
            # The fonts family.in names are among them; a font added later reconfigures
            file(GLOB fonts CONFIGURE_DEPENDS ${folder}/*.ttf)
            add_custom_command(OUTPUT ${conv}/${rel} ${coverage}
                COMMAND ${PYTHON_EXECUTABLE} -I ${JANUS_SYS_ROOT}/tools/gen_font_family.py
                        --out ${conv}/${rel} --coverage ${coverage} ${folder}
                DEPENDS ${abs} ${fonts} ${JANUS_SYS_ROOT}/tools/gen_font_family.py
                COMMENT "Describing the font family ${rel} for /sys")
            set(abs ${conv}/${rel})
        elseif(rel STREQUAL "lang/index.txt")
            get_property(packs GLOBAL PROPERTY janus_sys_packs)
            add_custom_command(OUTPUT ${abs}
                COMMAND ${PYTHON_EXECUTABLE} -I ${JANUS_SYS_ROOT}/tools/gen_lang_index.py
                        --out ${abs} ${packs}
                DEPENDS ${packs} ${JANUS_SYS_ROOT}/tools/gen_lang_index.py
                        ${JANUS_SYS_ROOT}/tools/kv.py
                COMMENT "Listing the languages for /sys")
        endif()
        list(APPEND args "${rel}=${abs}")
        list(APPEND deps ${abs})
    endforeach()

    get_property(check_pages GLOBAL PROPERTY JANUS_CHECK_PAGES)
    set(validation "")
    if(check_pages)
        set(validation --check-pages)
    endif()
    add_custom_command(OUTPUT ${img}
        COMMAND ${PYTHON_EXECUTABLE} ${JANUS_SYS_ROOT}/tools/mksys.py --out ${img} ${validation}
                --size ${sys_size} --block ${block} --read ${read_size} --prog ${prog_size}
                --cache ${cache_size} --lookahead ${lookahead_size}
                --block-cycles ${block_cycles} ${args}
        DEPENDS ${deps} ${JANUS_SYS_ROOT}/tools/mksys.py ${JANUS_SYS_ROOT}/tools/repeat_source.py
                ${JANUS_SYS_ROOT}/tools/repeat_tool.c ${JANUS_SYS_ROOT}/gui/loader/source/repeat.c
                ${JANUS_SYS_ROOT}/gui/loader/source/grammar.h
                ${JANUS_SYS_ROOT}/gui/loader/source/ui.h
        COMMENT "Making the /sys image")
    add_custom_target(janus_sys_img ALL DEPENDS ${img})

    get_property(variants GLOBAL PROPERTY janus_sys_variants)
    foreach(variant ${variants})
        string(REPLACE "|" ";" pair "${variant}")
        list(GET pair 0 name)
        set(exclude "")
        list(LENGTH pair n)
        if(n GREATER 1)
            list(GET pair 1 exclude)
        endif()
        get_property(vargs GLOBAL PROPERTY janus_sys_variant_${name})
        set(vdeps ${deps})
        foreach(arg ${vargs})
            string(REGEX REPLACE "^[^=]*=" "" abs "${arg}")
            list(APPEND vdeps ${abs})
        endforeach()
        set(excluded 0)
        foreach(arg ${args})
            string(REGEX REPLACE "=.*" "" rel "${arg}")
            if(exclude AND rel MATCHES "${exclude}")
                math(EXPR excluded "${excluded} + 1")
            else()
                list(APPEND vargs "${arg}")
            endif()
        endforeach()
        if(exclude AND excluded EQUAL 0)
            message(FATAL_ERROR
                    "janus_sys_variant(${name}): EXCLUDE \"${exclude}\" matches no file of /sys")
        endif()
        set(vimg ${CMAKE_BINARY_DIR}/sys-${name}.img)
        add_custom_command(OUTPUT ${vimg}
            COMMAND ${PYTHON_EXECUTABLE} ${JANUS_SYS_ROOT}/tools/mksys.py --out ${vimg}
                    --size ${sys_size} --block ${block} --read ${read_size} --prog ${prog_size}
                    --cache ${cache_size} --lookahead ${lookahead_size}
                    --block-cycles ${block_cycles} ${vargs}
            DEPENDS ${vdeps} ${JANUS_SYS_ROOT}/tools/mksys.py
            COMMENT "Making the /sys image sys-${name}.img")
        add_custom_target(janus_sys_img_${name} ALL DEPENDS ${vimg})
    endforeach()

    file(WRITE ${CMAKE_BINARY_DIR}/sys_layout.h.tmp
         "/* Generated by cmake/janus_sys.cmake from the devicetree. Do not edit. */\n"
         "#define JANUS_SYS_FLASH_SIZE ${flash_size}u\n"
         "#define JANUS_SYS_OFFSET ${sys_off}u\n"
         "#define JANUS_SYS_SIZE ${sys_size}u\n")
    file(COPY_FILE ${CMAKE_BINARY_DIR}/sys_layout.h.tmp ${CMAKE_BINARY_DIR}/sys_layout.h
         ONLY_IF_DIFFERENT)
    file(REMOVE ${CMAKE_BINARY_DIR}/sys_layout.h.tmp)

    if(JANUS_SYS_BROKEN)
        set(broken 1)
    else()
        set(broken 0)
    endif()
    # sysflash runs hal_sifli's sifli_bbm, the firmware's, over the flash file
    # (ports/host/sysflash_bbm.c)
    set(hal ${ZEPHYR_HAL_SIFLI_MODULE_DIR}/hal)
    if(CONFIG_JANUS_NAND_SIM)
        include(ExternalProject)
        set(tool ${CMAKE_BINARY_DIR}/sysflash/janus_sysflash)
        ExternalProject_Add(janus_sysflash
            SOURCE_DIR ${JANUS_SYS_ROOT}/ports/host
            BINARY_DIR ${CMAKE_BINARY_DIR}/sysflash
            CMAKE_ARGS -DCMAKE_BUILD_TYPE=Debug -DJANUS_HAL_SIFLI=${hal}
            INSTALL_COMMAND ""
            BUILD_BYPRODUCTS ${tool})
        set(flags "")
        if(broken)
            set(flags --broken)
        endif()
        # Every build: the tool only writes what differs, and /user stays
        add_custom_target(janus_sys_flash ALL
            COMMAND ${tool} ${flags} ${CMAKE_BINARY_DIR}/flash.bin ${flash_size} ${img}
                    ${sys_off} ${sys_size}
            DEPENDS janus_sysflash janus_sys_img
            COMMENT "Putting the /sys image into flash.bin")
    endif()
endfunction()
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL janus_sys_generate)
