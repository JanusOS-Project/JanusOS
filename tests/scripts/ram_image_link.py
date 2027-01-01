#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
"""
The Bluetooth addresses of a RAM image (docs/architecture/link-session.md, "Three addresses"), end
to end: a JBM and a RAM image in QEMU, start after start with one RAM and one flash file as on a
watch, and a client with a radio of its own (tools/companion/phone.py). For the CTest
qemu_link_ram_image:

  ram_image_link.py --bridge BRIDGE --jbm ELF --image ELF --dir DIR --record OFF

Both programs are built with jbm/boards/mps2_chain.overlay and tests/e2e/radio.overlay
(docs/development/testing.md, "The RAM image"). The client is allowed once, on JBM's console, and
has only its key after that. It sends JBM a RAM package, finds the image at an address nobody has
seen, comes back to JBM at its second address, and does it all again: the image is then at yet
another address. No question is asked again, and the flash is byte for byte what it was.

The consoles go to DIR/ram_image_link.log, which is printed if it fails. Ends with 77, for CTest a
test skipped, where this Python has no Bumble.
"""

import argparse
import asyncio
import filecmp
import importlib.util
import os
import pathlib
import re
import shutil
import struct
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def module(name):
    """A script beside this one."""
    spec = importlib.util.spec_from_file_location(name, HERE / f'{name}.py')
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


# Ends with 77 where there is no Bumble
companion_link = module('companion_link')
ram_image = module('ram_image')
phone, session = companion_link.phone, companion_link.link_session
Page, check, chain = companion_link.Page, companion_link.check, ram_image.chain

PACKAGE = ROOT / 'tests/dfu/rec/ram.rec'
# An entry of it that is an answer waited for, not a frame of the page's
EXPECT = 2
# DFU_REBOOT_JBM (dfu/include/dfu/dfu.h)
INTO_JBM = b'\1'


def recording():
    """
    What a recording has (tools/webota/record.mjs): (a message of the page's, None), or (None, the
    answer's id and result code) where it waits for one.
    """
    data = PACKAGE.read_bytes()
    frames = session.Reassembler()
    at = 8
    while at < len(data):
        who, length = struct.unpack_from('<HH', data, at)
        part = data[at + 4:at + 4 + length]
        at += 4 + length
        if who == EXPECT:
            ident, size, code = struct.unpack('<HBxH', part)
            yield None, (ident, code.to_bytes(size, 'little'))
        elif whole := frames.push(part):
            yield whole[1], None


class Board:
    """The watch: one program at a time, with the RAM and the flash of the one before."""

    def __init__(self, args, air, log, name='ram_image_link'):
        self.args, self.air, self.log = args, air, log
        self.files = tempfile.mkdtemp(prefix='janus-ram-image.', dir='/dev/shm')
        self.flash = chain.Flash(os.path.join(args.dir, f'{name}.bin'), args.record)
        self.controller = self.console = None
        self.said = []

    async def start(self, program, ready='advertising as'):
        """Until it advertises, or says ready."""
        self.controller = phone.Files(self.air, self.files)
        self.console = phone.Watch(self.air, self.args.bridge, program, self.flash.path, self.log)
        self.console.args = [
            self.args.bridge, '--no-sys', '--no-reboot', '--ram', os.path.join(self.files, 'ram'),
            '--hci', self.files, '--script', '-', '--flash', self.flash.path, program]
        await self.console.start(ready)

    async def ended(self, status):
        """The program has restarted the watch, or exited for the one in its RAM."""
        await self.console.until(rf'^bridge: QEMU exited, status {status}$')
        await self.off()

    async def off(self):
        if self.console:
            await self.console.stop()
            self.said += [line for line in self.console.lines if line]
            self.console = None
        if self.controller:
            self.controller.close()
            self.controller = None

    async def close(self):
        await self.off()
        shutil.rmtree(self.files)


async def find(p, name):
    """The program that is on the air, by its name: its address, and a page connected to it."""
    kind = phone.core.AdvertisingData.Type
    found = await p.scan(phone.SERIAL)
    names = [bytes(data).decode() for at, data in found.response.ad_structures
             if at in (kind.COMPLETE_LOCAL_NAME, kind.SHORTENED_LOCAL_NAME)]
    check('the name', bool(names) and name.startswith(names[0]), True)
    check('a random address', found.address.is_static, True)
    page = await Page(await p.connect(found), None).open()
    return bytes(found.address)[::-1], page


async def known(p, name, key):
    """The same with the client's key: no question. And what the program says of itself."""
    address, page = await find(p, name)
    page.client = session.Client(key)
    await page.resume()
    info = await page.request(Page.DEVICE_INFO, b'\0')
    return address, page, info[28:60].split(b'\0')[0].decode(), \
        bool(info[session.INFO_FLAGS] & session.INFO_MOVES)


async def load(board, page):
    """The RAM package, which JBM takes in its menu, and starts."""
    await board.console.until('jbm: menu published')
    for message, answer in recording():
        if message:
            await page.send(page.client.sender.seal(message), session.SEALED)
            continue
        ident, body = session.parse(page.client.receiver.open(await page.next(session.SEALED)))
        check("JBM's answer", (ident, body[:len(answer[1])]), answer)
    await board.console.until('jbm_ram: starting the program from RAM')
    await board.ended(ram_image.EXIT_JANUS)


async def image(board, p, key):
    """The image, started as JBM's trampoline does. Its address."""
    state, *_ = board.flash.retained()
    board.flash.retain(state, chain.HANDOFF_MAGIC, ram_image.NONE, 0)
    await board.start(board.args.image)
    address, page, version, moves = await known(p, 'JanusOS', key)
    check('the program', re.fullmatch(r'JanusOS \S+\+ram(trace)?', version) is not None, True)
    check('JBM is at another address', moves, True)
    await page.request(Page.REBOOT, INTO_JBM)
    check('the connection ends', await page.link.over(), companion_link.ENDED_BY_WATCH)
    await board.ended(0)
    return address


async def test(args, log):
    first, second = companion_link.addresses(companion_link.UID)
    air = await phone.Air().open()
    board = Board(args, air, log)
    flash = board.flash
    chain.simnand.new(flash.path)
    with flash.nand() as n:
        chain.simnand.table(n)
    flash.retain(0, 0, 0, 0)
    before = flash.path + '.before'
    chain.copy_sparse(flash.path, before)
    try:
        p = await phone.Phone('client', 'F0:F1:F2:F3:F4:01').start(air)
        await board.start(args.jbm)
        address, page = await find(p, 'Janus Boot Manager')
        check("a JBM that knows of no phone is at the watch's address", address, first)
        number = await page.ask()
        shown = await board.console.until(r'TEST: allow the client with the number (\d{6})\?')
        check('the same six digits on both', shown[1] == number, True)
        await board.console.type('y')
        await page.allowed()
        key = page.client.key
        info = await page.request(Page.DEVICE_INFO, b'\0')
        check('JanusOS is where JBM is', info[session.INFO_FLAGS] & session.INFO_MOVES, 0)
        seen = [first, second]
        for _ in range(2):
            await load(board, page)
            address = await image(board, p, key)
            print(f'  the image is at {address.hex(":")}')
            check('at an address of its own', address in seen, False)
            seen.append(address)
            await board.start(args.jbm)
            address, page, version, moves = await known(p, 'Janus Boot Manager', key)
            check('the program', version.startswith('Janus Boot Manager '), True)
            check('JBM is at its second address', address, second)
            check('and JanusOS at another', moves, True)
        await board.off()
        asked = [line for line in board.said if 'TEST: allow' in line]
        check('questions', len(asked), 1)
        check('errors on the console',
              [line for line in board.said if companion_link.trouble(line)], [])
        check('the flash is as it was', filecmp.cmp(flash.path, before, shallow=False), True)
    finally:
        await board.close()
        await air.close()
        for path in (flash.path, flash.reg, before):
            pathlib.Path(path).unlink(missing_ok=True)


def main():
    p = argparse.ArgumentParser(description="A RAM image's Bluetooth addresses.")
    for name in ('bridge', 'jbm', 'image', 'dir'):
        p.add_argument(f'--{name}', required=True)
    p.add_argument('--record', required=True, type=lambda s: int(s, 0))
    args = p.parse_args()
    log = pathlib.Path(args.dir) / 'ram_image_link.log'
    try:
        with open(log, 'w', encoding='utf-8', errors='replace') as f:
            asyncio.run(test(args, f))
    except BaseException:
        print(log.read_text(encoding='utf-8', errors='replace'))
        raise
    print('ram_image_link: passed')


if __name__ == '__main__':
    main()
