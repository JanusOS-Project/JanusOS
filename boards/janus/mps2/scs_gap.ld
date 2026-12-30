/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (c) 2026 Troy Mitchell <me@troy-y.org> */
/*
 * No code in 0x1000E000-0x1000EFFF, the 4 KiB that share QEMU's TLB slots with the System Control
 * Space (0xE000E000-0xE000EFFF, 13 * 256 MiB above) at every TLB size up to 2^18 entries of
 * 1 KiB. Zephyr writes the MPU registers there on every context switch, and each write flushes
 * QEMU's TLB. When the code doing it, or the SysTick and NVIC code, shares those slots, the two
 * pages evict each other. QEMU 11.1 then miscounts the entries in use, because an MMIO entry
 * never hits in its victim TLB. It grows the TLB to 2^19 entries, 16 MiB, and clears all of it
 * at each flush. The guest runs the same instructions in the same emulated time, but a Twister
 * run takes ten times as long on the host.
 *
 * Included in rom_start after the vector table, which stays at the start where the CPU reads
 * it. Inside the section, "." counts from its start, CONFIG_FLASH_BASE_ADDRESS.
 */
#if CONFIG_FLASH_BASE_ADDRESS != 0x10000000
#error "scs_gap.ld places the gap for code at 0x10000000"
#endif
. = MAX(., 0xF000);
