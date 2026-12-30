# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The PSRAM is one memory at two addresses (hk10promax.dtsi): the board's linker script keeps a
# program's code and data apart in it

set(BOARD_LINKER_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/psram.ld)
