# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Run in QEMU, as mps2/an521/cpu0 is (Zephyr's boards/arm/mps2/board.cmake, which has already
# set up QEMU's runner)

if(CONFIG_BOARD_MPS2_AN521_CPU0_JANUS)
  set(SUPPORTED_EMU_PLATFORMS qemu)
  set(QEMU_CPU_TYPE cortex-m33)
  set(QEMU_BOARD_FLAGS
    -cpu ${QEMU_CPU_TYPE}
    -machine mps2-an521
    -m 16
    -vga none
    )
  if(CMAKE_HOST_UNIX)
    list(APPEND QEMU_EXTRA_FLAGS -chardev pty,id=hostS0 -serial chardev:hostS0)
  endif()
endif()
