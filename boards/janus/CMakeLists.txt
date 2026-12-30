# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The QEMU board extension: Zephyr adds only the CMakeLists.txt of the board a board
# extension extends, so the module builds it

if(CONFIG_BOARD_MPS2_AN521_CPU0_JANUS)
    zephyr_library_named(janus_board)
    zephyr_library_sources(mps2/board.c)
    # Code starts at 0x1000F000, above the window that shares QEMU's TLB slots with the
    # System Control Space (mps2/scs_gap.ld); after the vector tables, whose keys sort first
    zephyr_linker_sources(ROM_START SORT_KEY 0x9janus mps2/scs_gap.ld)
endif()
