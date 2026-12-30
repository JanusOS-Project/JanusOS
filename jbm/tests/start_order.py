#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The order of JBM's start on a watch, read from its ELF: what runs before count_start()
# (jbm/start/fallback.c), which counts the start and takes the way back to what ran before JBM.
# Whatever hangs or dies ahead of it does so at every start, and never lets the watch go back. So
# only what is in BEFORE and HOOKS may, each for the reason beside it, and the watchdog first.
#
#   start_order.py zephyr.elf
#
# Prints what runs, in its order, then "start order: passed", or what is wrong; exits 0 or 1.

import struct
import sys

COUNT = 'count_start'
WATCHDOG = 'wdt_sf32lb_start_at_boot'
# By the name of the function, or of a device, which has no function of its own to run
BEFORE = {
    WATCHDOG: 'resets a start that hangs in any of the rest; writes its registers and waits for nothing',
    'logram_init': 'the log of the start before is kept in RAM: reads and writes that alone',
    'crash_init': 'has a fatal error recorded: sets two pointers',
    'backup-registers@30': 'where the count is, in the RTC, which has power and clock at all times',
}
# What Zephyr calls ahead of PRE_KERNEL_1 beside the init entries, by the names it has for them
# (zephyr/platform/hooks.h), and the kernel's own list of such functions (K_KERNEL_INIT_PRE())
HOOKS = {
    'soc_early_init_hook': 'the caches on: the core alone',
    'init_mem_slab_module': "the kernel's fixed memory slabs made: writes their blocks in RAM alone",
}
HOOK_NAMES = ('soc_early_reset_hook', 'soc_reset_hook', 'soc_prep_hook', 'soc_per_core_init_hook',
              'soc_early_init_hook', 'board_early_init_hook')
SHT_PROGBITS, SHT_SYMTAB, SHF_ALLOC = 1, 2, 2
STT_FUNC = 2
# struct init_entry, and where struct device has its name and its init function
ENTRY, DEV_NAME, DEV_INIT = 8, 0, 20


class Elf:
    """A 32-bit little endian ELF: its symbols, and what is at an address."""

    def __init__(self, path):
        with open(path, 'rb') as f:
            self.b = f.read()
        if self.b[:6] != b'\x7fELF\x01\x01':
            raise SystemExit(f'start order: {path} is no 32-bit ELF')
        off, = struct.unpack_from('<I', self.b, 32)
        size, count = struct.unpack_from('<2H', self.b, 46)
        self.sections = [struct.unpack_from('<7I', self.b, off + i * size) for i in range(count)]
        self.symbols, self.functions = {}, {}
        for _, kind, _, _, at, length, link in self.sections:
            if kind != SHT_SYMTAB:
                continue
            names = self.sections[link][4]
            for o in range(at, at + length, 16):
                name, value, _, info = struct.unpack_from('<3IB', self.b, o)
                name = self.text(names + name)
                self.symbols[name] = value
                if info & 15 == STT_FUNC:
                    self.functions.setdefault(value & ~1, name)

    def text(self, off):
        return self.b[off:self.b.index(b'\0', off)].decode()

    def offset(self, addr):
        for _, kind, flags, base, at, length, _ in self.sections:
            if kind == SHT_PROGBITS and flags & SHF_ALLOC and base <= addr < base + length:
                return at + addr - base
        raise SystemExit(f'start order: nothing at 0x{addr:08x} in the ELF')

    def word(self, addr):
        return struct.unpack_from('<I', self.b, self.offset(addr))[0]

    def function(self, addr):
        return self.functions.get(addr & ~1, f'0x{addr:08x}')


def entries(elf):
    """The name of each init entry, in the order Zephyr runs them: a device's with its init function,
    if it has one."""
    for at in range(elf.symbols['__init_start'], elf.symbols['__init_end'], ENTRY):
        fn, dev = elf.word(at), elf.word(at + 4)
        if dev == 0:
            yield elf.function(fn)
            continue
        name, init = elf.text(elf.offset(elf.word(dev + DEV_NAME))), elf.word(dev + DEV_INIT)
        yield f'{name}, {elf.function(init)}()' if init else name


def hooks(elf):
    """The name of each function Zephyr calls before PRE_KERNEL_1 that is no init entry."""
    yield from (name for name in HOOK_NAMES if name in elf.symbols)
    kernel = '_k_kernel_init_pre_entry_list_'
    for at in range(elf.symbols[kernel + 'start'], elf.symbols[kernel + 'end'], 4):
        yield elf.function(elf.word(at))


def main():
    if len(sys.argv) != 2:
        raise SystemExit('usage: start_order.py zephyr.elf')
    elf = Elf(sys.argv[1])
    bad = []
    for name in hooks(elf):
        print(f'start order: {name}: {HOOKS.get(name, "NOT IN THE LIST")}')
        if name not in HOOKS:
            bad.append(f'{name}() runs before {COUNT}()')
    order = list(entries(elf))
    if not order or order[0] != WATCHDOG:
        bad.append(f'the watchdog is not first: {WATCHDOG}() is '
                   f'{"later" if WATCHDOG in order else "missing"}')
    if COUNT in order:
        for name in order[:order.index(COUNT)]:
            print(f'start order: {name}: {BEFORE.get(name, "NOT IN THE LIST")}')
            if name not in BEFORE:
                bad.append(f'{name} runs before {COUNT}()')
    else:
        bad.append(f'{COUNT}() is missing: no start is counted')
    for what in bad:
        print(f'start order: FAILED: {what}')
    if not bad:
        print(f'start order: {COUNT}, then {len(order) - order.index(COUNT) - 1} more')
        print('start order: passed')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
