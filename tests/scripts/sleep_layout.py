#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The entire wait and both memory callbacks run with PSRAM unavailable.

import argparse
import re
import subprocess
from pathlib import Path

from elftools.elf.elffile import ELFFile


def require(condition, detail):
    if not condition:
        raise SystemExit(detail)


def check_handoff(listing):
    # Inspect the linked callback, including its prologue and spills. A
    # failed cache operation may store elapsed cycles and return. Only
    # paths that actually reach the stack switch require clean frames.
    code = {}
    for line in listing.splitlines():
        match = re.match(r'^\s*([0-9a-f]+):\s+([a-z0-9.]+)\s*(.*)', line)
        if match:
            code[int(match[1], 16)] = (match[2].split('.')[0], match[3])
    require(code, 'missing SysTick rate callback')
    addresses = sorted(code)
    following = dict(zip(addresses, addresses[1:]))
    visited = set()
    pending = [(addresses[0], False)]
    handoff = False
    while pending:
        address, clean = pending.pop()
        if (address, clean) in visited:
            continue
        visited.add((address, clean))
        op, args = code[address]
        if op in ('bl', 'blx'):
            if 'sf32lb_dvfs_stack' in args:
                require(clean, 'DVFS handoff exposes dirty external stack frames')
                handoff = True
                continue
            clean = 'arch_dcache_flush_and_invd_all' in args
        elif op.startswith(('push', 'str', 'stm', 'vpush', 'vstr', 'vstm')):
            clean = False
        elif op == 'bx' or ('pc' in args and op.startswith(('pop', 'ldm'))):
            continue
        elif op.startswith(('b', 'cbz', 'cbnz')) and '<' in args:
            target = re.search(r'([0-9a-f]+)\s+<', args)
            require(target and int(target[1], 16) in code, f'unknown handoff target {args}')
            pending.append((int(target[1], 16), clean))
            if op == 'b':
                continue
        if address in following:
            pending.append((following[address], clean))
    require(handoff, 'no reachable SRAM clock handoff')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--objdump', required=True)
    parser.add_argument('--elf', required=True)
    parser.add_argument('--bin', required=True)
    parser.add_argument('--image-probe', action='store_true',
                        help='verify the first readback runs from SRAM')
    parser.add_argument('--data-probe', action='store_true',
                        help='check retained data coverage across PSRAM regions')
    parser.add_argument('--dvfs', action='store_true',
                        help='check the retained clock and memory timing path')
    parser.add_argument('--timer-only', action='store_true',
                        help='check the instrumented CPUFreq build without retention')
    args = parser.parse_args()
    image = Path(args.bin).read_bytes()
    with open(args.elf, 'rb') as stream:
        elf = ELFFile(stream)
        symbols = {s.name: s['st_value'] for s in elf.get_section_by_name('.symtab').iter_symbols()}
        code = elf.get_section_by_name('.sf32lb_pm')
        if args.timer_only:
            require(code is None and 'sf32lb_sleep_core' not in symbols,
                    'retained code present in timer-only image')
            for name in ('port_cpu_idle', 'cpu_freq_pstate_set', 'pmon_clock_begin'):
                require(name in symbols, f'missing timer-only clock path: {name}')
            print('Timer idle retains CPUFreq and clock accounting')
            return
        start, size = code['sh_addr'], code['sh_size']
        end = start + size
        low = symbols['__sf32lb_stack_begin']
        high = symbols['__sf32lb_stack_end']
        # Past the loader and log RAM. Leave the boot trampoline and mailbox rings alone.
        limit = start + 0x4000
        require(symbols['__LOG_RAM_start'] + 68 * 1024 <= start < end <= low < high <= limit,
                'unsafe PM SRAM range')
        require(limit <= symbols['__BOOT_TRAMP_start'] < symbols['__HCPU_MBOX_start'],
                'PM SRAM overlaps boot trampoline or mailbox')
        require(high % 8 == 0 and high - low >= 2048, 'invalid private stack')
        note = elf.get_section_by_name('.sf32lb_note')
        if note is not None:
            require(note['sh_type'] == 'SHT_NOBITS' and note['sh_size'] == 32,
                    'PM note should be one NOLOAD line')
            require(high <= note['sh_addr'] == symbols['__sf32lb_pm_note'] == limit - 32,
                    'PM note moved or overlaps private stack')
        if args.image_probe:
            probe = symbols.get('sf32lb_check_image', 0) & ~1
            require(start <= probe < end, 'missing SRAM image readback')
            load = symbols['__sf32lb_pm_load']
            require(0x10000000 <= load < 0x10800000 and load % 32 == 0 and size >= 32,
                    'unaligned image sample or outside code PSRAM')
        if args.data_probe:
            positions = set()
            lengths = {'probe_data': 128, 'probe_zero': 256, 'probe_noinit': 128}
            table = elf.get_section_by_name('.symtab')
            for label, count in lengths.items():
                hits = table.get_symbol_by_name(label)
                require(hits and len(hits) == 1, f'missing or duplicate PSRAM sample {label}')
                entry = hits[0]
                addr = entry['st_value']
                require(0x60000000 <= addr and addr + count <= 0x60800000,
                        f'{label} outside data PSRAM')
                require(addr % 32 == 0 and entry['st_size'] == count,
                        f'{label} must own whole cache lines')
                positions.add(entry['st_shndx'])
            require(len(positions) == 3, 'PSRAM samples must cover different sections')
        offset = symbols['__sf32lb_pm_load'] - symbols['_vector_table']
        require(offset > 0 and image[offset:offset + size] == code.data(), 'missing SRAM load image')

        # Interprocedural optimization can remove the unused supply step.
        waits = [s for s in symbols if re.fullmatch(r'retained_wait(?:\.(?:isra|constprop)\.\d+)*', s)]
        require(len(waits) == 1, 'expected one retained wait routine')
        for name in ('sf32lb_sleep_stack', 'sf32lb_sleep_core', waits[0],
                     'sf32lb_memory_suspend', 'sf32lb_memory_resume'):
            require(start <= (symbols[name] & ~1) < end, f'{name} outside SRAM')
        if args.dvfs:
            for name in ('sf32lb_dvfs_stack', 'sf32lb_dvfs_core',
                         'sf32lb_memory_prepare', 'sf32lb_memory_retime'):
                require(start <= (symbols[name] & ~1) < end, f'{name} outside SRAM')
            for table in ('s_cs_timing', 's_latency'):
                require(any(start <= s['st_value'] < end for s in
                            elf.get_section_by_name('.symtab').get_symbol_by_name(table) or []),
                        f'missing retained timing table {table}')
        for name, value in symbols.items():
            if start <= value < end:
                require('veneer' not in name, f'unexpected trampoline {name}')

    listing = subprocess.check_output([args.objdump, '-d', '-j', '.sf32lb_pm', args.elf],
                                      text=True)
    for caller, target in (('sf32lb_sleep_stack', 'sf32lb_sleep_core'),
                           ('sf32lb_sleep_core', waits[0])):
        body = listing.partition(f'<{caller}>:')[2].split('\n\n', 1)[0]
        require(re.search(rf'\bbl(?:\.w)?\s+[0-9a-f]+\s+<{re.escape(target)}>', body),
                f'{caller} must call {target} on the private stack')
    if args.dvfs:
        if 'arch_dcache_enable' in symbols:
            callback = subprocess.check_output(
                [args.objdump, '--no-show-raw-insn', '--disassemble=apply_rate', args.elf],
                text=True)
            check_handoff(callback)
        require('MSPLIM' in listing.upper(), 'missing interrupt stack limit')
        require(len(re.findall(r'\bbl(?:\.w)?\s+[0-9a-f]+\s+<sf32lb_dvfs_core>',
                               listing)) == 2, 'both stack paths must call the DVFS core')
        for target in re.findall(r'\.word\s+0x([16]0[0-7][0-9a-f]{5})\b', listing):
            require(int(target, 16) == symbols['__sf32lb_pm_load'],
                    f'unexpected external pointer in retained code {target}')
    if args.image_probe:
        calls = re.findall(r'\bbl(?:\.w)?\s+[0-9a-f]+\s+<([^>]+)>', listing)
        require('sf32lb_memory_resume' in calls and 'sf32lb_check_image' in calls and
                calls.index('sf32lb_memory_resume') < calls.index('sf32lb_check_image'),
                'missing or misplaced readback after the memory callback')
    for line in listing.splitlines():
        branch = re.search(r'\s(?:bl?|b[a-z]{2}|cbn?z)(?:\.\w+)?\s+(?:r\d+,\s*)?([0-9a-f]+)\s+<', line)
        if branch:
            require(start <= int(branch[1], 16) < end, f'branch leaves SRAM: {line}')
        require(not re.search(r'\sblx\s+r\d+', line), f'indirect call in SRAM: {line}')
    require(re.search(r'\bwfi\b', listing) and 'PSPLIM' in listing.upper(), 'missing wait or stack limit')
    print(f'PM code [{start:#x}, {end:#x}) stack [{low:#x}, {high:#x}) image +{offset:#x}')


if __name__ == '__main__':
    main()
