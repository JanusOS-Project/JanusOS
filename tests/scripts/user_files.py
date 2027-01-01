#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# A JanusOS built without the resource editor, as a release is, on a watch whose /user holds
# resources that a build with it put there. For the CTest qemu_user_files:
#
#   user_files.py --bridge EXE --program ELF --tables DIR --out DIR --record OFF
#                 --user OFF --size SIZE --block SIZE --read SIZE --prog SIZE --cache SIZE
#                 --lookahead SIZE --block-cycles N
#
# The resources are user_files/, a watch face, the system's pages and its language packs as
# JanusOS a034f902 of 12 December 2026 had them, of formats that this one does not read: read in
# place of those on /sys they have it show the recovery screen and never confirm itself. With them
# are settings as that JanusOS saved them. The flash is one that JBM has taken over, the program on
# trial in slot A, /user JanusOS's already.
#
# It starts twice. Both times the settings are those saved, the watch face and the power menu are
# those of /sys, and the log says that the resources on /user are passed over. The first start
# confirms slot A, the second finds it confirmed. After each every file is as it was.
#
# Prints "user_files: passed", or what went wrong; exits 0 or 1. The logs are in --out.

import argparse
import importlib.util
import os
import re
import struct
import subprocess
import sys
import zlib

import littlefs

HERE = os.path.dirname(os.path.abspath(__file__))
FILES = os.path.join(HERE, 'user_files')


def module(name, path):
    """A script of the tree's: run with -I, none is on the path."""
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


chain = module('boot_chain', os.path.join(HERE, '..', '..', 'jbm', 'tests', 'boot_chain.py'))
simnand = chain.simnand
Fail, expect = chain.Fail, chain.expect

# enum boot_target and enum boot_rec_type (boot/include/boot/record.h)
JANUS_A, NONE = 0, 0xff
USER_READY = 5
# /user's file of settings (CONFIG_SETTINGS_FILE_PATH), and what is saved in it
SETTINGS = 'settings/run'
SAVED = (('display/brightness', bytes([30])), ('display/timeout_s', struct.pack('<H', 45)),
         ('locale/language', b'zh'.ljust(8, b'\0')))
FIRST = 'until 60000 confirmed slot A in the boot record\n'
SECOND = 'wait 6000\n'
SCRIPT = '''\
x dc get settings/display
until 15000 settings/display: brightness
x dc get settings/locale
until 15000 settings/locale: language
x tree
x power_menu
until 15000 power: menu open
x echo bridge done
until 15000 bridge done
'''
# What each start says: the settings, a line of the watch face that a034f902's language packs do
# not have, and the resources passed over
SAID = (r'settings/display: brightness=30 [^\n]*timeout_s=45\b', r'settings/locale: language="?zh"? ',
        r'lv_label [^\n]*"目标 10,000"', r'resources on /user are passed over')
WRONG = ('ZEPHYR FATAL ERROR', 'recovery screen', 'System files damaged', 'did not come', 'cannot',
         'preparation failed', 'expected Janus Page', 'formatted', 'stopped answering',
         'bridge: QEMU exited')


class User(littlefs.UserContext):
    """/user on the flash file: read there, and written by flush()."""

    def __init__(self, flash, args):
        super().__init__(0)
        self.flash, self.off, self.block = flash, args.user, args.block
        self.changed = {}

    def data(self, block):
        if block in self.changed:
            return self.changed[block]
        return self.flash.read(self.off + block * self.block, self.block)

    def read(self, cfg, block, off, size):
        return self.data(block)[off:off + size]

    def prog(self, cfg, block, off, data):
        now = bytearray(self.data(block))
        now[off:off + len(data)] = data
        self.changed[block] = now
        return 0

    def erase(self, cfg, block):
        self.changed[block] = bytearray(b'\xff' * self.block)
        return 0

    def flush(self):
        for block, data in self.changed.items():
            self.flash.write(self.off + block * self.block, bytes(data))
        self.changed = {}


def volume(a):
    user = User(a.flash, a)
    return user, littlefs.LittleFS(
        context=user, mount=False, block_size=a.block, block_count=a.size // a.block,
        read_size=a.read, prog_size=a.prog, cache_size=a.cache, lookahead_size=a.lookahead,
        block_cycles=a.block_cycles)


def resources():
    """The files of user_files/, by their paths on /user."""
    found = {}
    for root, _, names in os.walk(FILES):
        for name in names:
            path = os.path.join(root, name)
            with open(path, 'rb') as f:
                found[os.path.relpath(path, FILES)] = f.read()
    return found


def kept(a):
    """Every file on /user but the settings'."""
    _, fs = volume(a)
    fs.mount()
    found = {}
    for root, _, names in fs.walk('/'):
        for name in names:
            path = os.path.join(root, name).lstrip('/')
            if path != SETTINGS:
                with fs.open(path, 'rb') as f:
                    found[path] = f.read()
    fs.unmount()
    return found


def table(a, name):
    with open(os.path.join(a.tables, name), 'rb') as f:
        return f.read()


def installed(a, *more):
    """The flash as JBM leaves it to the first start of the program: on trial, and more records."""
    flash = a.flash
    simnand.new(flash.path)
    with flash.nand() as n:
        simnand.table(n)
    flash.write(0, table(a, 'ftab_sim.bin'))
    flash.write(chain.BLOCK, table(a, 'ftab_sim_backup.bin'))
    records = b''
    for seq, (kind, target) in enumerate(((chain.PREPARED, JANUS_A), (chain.IMAGE_OK, JANUS_A),
                                          *more), 1):
        page = chain.RECORD.pack(chain.RECORD_MAGIC, chain.RECORD_VERSION, kind, seq, target,
                                 0, 0, 1, 4096, 0x1234, 0, 0, 0, b'0.0.1', 0)[:-4]
        records += (page + struct.pack('<I', zlib.crc32(page))).ljust(chain.PAGE, b'\xff')
    flash.write(flash.record_off, records)


def make(a):
    """A watch that JanusOS has run on before, with the files on its /user."""
    installed(a, (USER_READY, NONE))
    user, fs = volume(a)
    fs.format()
    fs.mount()
    files = resources()
    # A line of the settings' file: its length, then the key, "=" and the value
    lines = [b'janus/settings/' + key.encode() + b'=' + value for key, value in SAVED]
    files[SETTINGS] = b''.join(struct.pack('<H', len(line)) + line for line in lines)
    for path, data in files.items():
        fs.makedirs(os.path.dirname(path), exist_ok=True)
        with fs.open(path, 'wb') as f:
            f.write(data)
    fs.unmount()
    user.flush()


def start(a, name, first, said):
    """One start of the program: it says what it is to, and nothing that is wrong."""
    script, log = (os.path.join(a.out, name + end) for end in ('.bridge', '.log'))
    with open(script, 'w') as f:
        f.write(first + SCRIPT)
    with open(log, 'w') as f:
        subprocess.run([a.bridge, '--no-reboot', '--script', script, '--flash', a.flash.path,
                        a.program],
                       stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT, timeout=180)
    with open(log, errors='replace') as f:
        text = f.read()
    print(f'{name}: {log}', flush=True)
    for line in text.splitlines():
        for wrong in WRONG:
            expect(wrong not in line, f'{name}: {line.strip()}')
    for what in SAID + said:
        n = len(re.findall(what, text))
        expect(n == 1, f'{name}: said {n} times: {what}')
    now = kept(a)
    expect(now == resources(), f'{name}: /user has {sorted(now)}, not all as they were')


def test(a):
    make(a)
    expect(kept(a) == resources(), '/user could not be made')
    start(a, 'first', FIRST, (r'boot: on trial, slot A\b', r'boot: confirmed slot A in'))
    start(a, 'second', SECOND, (r'boot: confirmed, slot A\b',))


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--bridge', required=True)
    p.add_argument('--program', required=True)
    p.add_argument('--tables', required=True)
    p.add_argument('--out', required=True)
    for name in ('record', 'user', 'size', 'block', 'read', 'prog', 'cache', 'lookahead',
                 'block-cycles'):
        p.add_argument('--' + name, required=True, type=lambda s: int(s, 0))
    a = p.parse_args()
    os.makedirs(a.out, exist_ok=True)
    a.flash = chain.Flash(os.path.join(a.out, 'flash.bin'), a.record)
    try:
        test(a)
    except Fail as e:
        print(f'user_files: FAILED: {e}')
        return 1
    except subprocess.TimeoutExpired as e:
        print(f'user_files: FAILED: a start did not end in {e.timeout:.0f} s')
        return 1
    print('user_files: passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
