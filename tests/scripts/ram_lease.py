#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
"""
A RAM image that gives the watch back to JBM by itself (CONFIG_JANUS_RAM_TEST_LEASE_S,
main/ram_lease.c) or fails on purpose (main/ram_fault.c), end to end: JBM takes a program for RAM
over the air, the image starts in its place, and however it ends, JBM comes up with its menu. For
the CTests qemu_ram_lease_*:

  ram_lease.py --bridge BRIDGE --jbm ELF --image ELF --dir DIR --record OFF --lease S
               --life S --fault-at S CASE

Both programs are built as for ram_image_link.py, the image with a lease of 10 to 18 s: a client that
does not ask for anything is sent away after 20. CASE is

  alone        nobody connects: it restarts a lease after its start, and not before
  allowed      a client the watch's user has allowed stays for longer than the lease, and it does
               not restart until a lease after that one is gone
  stranger     a client that is connected and not allowed changes nothing
  power_off    the power menu's "Power off" is refused, and the image goes on until its lease is over
  life         an image with a lifetime, of 12 s more than the lease or longer: an allowed client is
               there all the time, and it restarts at the end of the lifetime and not before
  crash, hang, hang_locked, no_radio
               the fault the image is built with. A hang with interrupts and a radio that does not
               start end with the lease, the others before it

All times are the watch's own. The consoles go to DIR/ram_lease_CASE.log, which is printed if it
fails. Ends with 77, for CTest a test skipped, where this Python has no Bumble.
"""

import argparse
import asyncio
import filecmp
import importlib.util
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('ram_image_link', HERE / 'ram_image_link.py')
link = importlib.util.module_from_spec(spec)
spec.loader.exec_module(link)

check, chain, phone, Page = link.check, link.chain, link.phone, link.Page

OVER = r'no allowed client for (\d+) s, restarting into JBM'
LIFE_OVER = r'up for (\d+) s, restarting into JBM'
# The lease is looked at once a second, and its line is written a moment after that
LATE = 1.5
RECOVERY = 1 << 8
# Of the boot state: starts of JBM that did not come up (boot/include/boot/state.h)
STARTS = 7 << 12


class Test:
    def __init__(self, args, board, p):
        self.args, self.board, self.phone = args, board, p
        self.key = None

    @property
    def watch(self):
        return self.board.console

    async def load(self):
        """A client is allowed into JBM, and sends it a program for RAM."""
        await self.board.start(self.args.jbm)
        _, page = await link.find(self.phone, 'Janus Boot Manager')
        await page.ask()
        await self.watch.until(r'TEST: allow the client with the number \d{6}\?')
        await self.watch.type('y')
        await page.allowed()
        self.key = page.client.key
        await link.load(self.board, page)
        state, *_ = self.board.flash.retained()
        check('starts counted as the program leaves', state & STARTS, 0)
        self.board.flash.retain(state, chain.HANDOFF_MAGIC, link.ram_image.NONE, 0)

    async def over(self, since, line=OVER, length=None):
        """The lease ends the image, its length after since. Or the lifetime, with its line."""
        length = length or self.args.lease
        said = await self.watch.until(line)
        check('its length', int(said[1]), length)
        took = await self.watch.when(line) - since
        print(f'  restarted after {took:.1f} s')
        check('not before it is over', took >= length, True)
        check('nor long after it', took < length + LATE, True)
        await self.board.ended(0)

    def stayed(self):
        """The client was connected until the image ended."""
        lines = [line for line in self.board.said if 'link: disconnected' in line]
        check('it was connected until then', lines, [])

    async def back(self):
        """JBM opens its menu, its first start since."""
        state, *_ = self.board.flash.retained()
        check("JBM's menu is asked for", state & RECOVERY, RECOVERY)
        check('and no start of its own counted', state & STARTS, 0)
        await self.board.start(self.args.jbm, 'start 1 of JBM not yet up')
        # It repeats the end of a crash's log, which is no crash of its own
        await self.watch.until('menu: asked', fail=None)

    async def image(self, ready='advertising as'):
        await self.board.start(self.args.image, ready)

    async def alone(self):
        await self.image()
        await self.over(0)

    async def allowed(self):
        await self.image()
        _, page, *_ = await link.known(self.phone, 'JanusOS', self.key)
        await self.watch.until('a trusted client is connected')
        await self.watch.sleep(self.args.lease + 5)
        await page.request(Page.DEVICE_INFO, b'\0')
        await page.link.disconnect()
        await self.watch.until(r'link: disconnected')
        await self.over(await self.watch.when(r'link: disconnected'))

    async def stranger(self):
        await self.image()
        _, page = await link.find(self.phone, 'JanusOS')
        await page.plain(Page.DEVICE_INFO, b'\0')
        await self.over(0)
        self.stayed()

    async def power_off(self):
        """As somebody would: the button slid all the way (power_menu.bridge)."""
        await self.image()
        await self.watch.sleep(3)
        await self.watch.send('power_menu')
        await self.watch.sleep(1)
        for step in ('p 78 215', 'm 210 215', 'm 328 215', 'r'):
            # Between two steps: the answer to the last is for until(), which sleep() would skip
            await self.watch.sleep(0.1)
            self.watch.process.stdin.write(f'{step}\n'.encode())
            await self.watch.process.stdin.drain()
        await self.watch.until('power off refused: this RAM image only ever restarts')
        await self.over(0)

    async def life(self):
        await self.image()
        _, page, *_ = await link.known(self.phone, 'JanusOS', self.key)
        await self.watch.until('a trusted client is connected')
        await self.watch.sleep(self.args.lease + 5)
        await page.request(Page.DEVICE_INFO, b'\0')
        await self.over(0, LIFE_OVER, self.args.life)
        self.stayed()

    async def crash(self):
        await self.image()
        await self.watch.until('TEST: crashing')
        await self.watch.until('ZEPHYR FATAL ERROR', fail=None)
        await self.board.ended(0)

    async def hang(self):
        await self.image()
        await self.watch.until('TEST: hanging, with interrupts')
        check('it hangs before the lease is over', self.args.fault_at < self.args.lease, True)
        await self.over(0)

    async def hang_locked(self):
        await self.image()
        await self.watch.until('TEST: hanging, interrupts locked')
        await self.board.ended(0)

    async def no_radio(self):
        await self.image('TEST: no radio')
        await self.over(0)


async def test(args, log):
    air = await phone.Air().open()
    board = link.Board(args, air, log, f'ram_lease_{args.case}')
    flash = board.flash
    chain.simnand.new(flash.path)
    with flash.nand() as n:
        chain.simnand.table(n)
    flash.retain(0, 0, 0, 0)
    before = flash.path + '.before'
    chain.copy_sparse(flash.path, before)
    try:
        t = Test(args, board, await phone.Phone('client', 'F0:F1:F2:F3:F4:01').start(air))
        await t.load()
        board.said.clear()
        await getattr(t, args.case)()
        ended = [line for line in board.said if 'restarting into JBM' in line]
        check('its timer ends it', len(ended), args.case not in ('crash', 'hang_locked'))
        await t.back()
        await board.off()
        check('the flash is as it was', filecmp.cmp(flash.path, before, shallow=False), True)
    finally:
        await board.close()
        await air.close()
        for path in (flash.path, flash.reg, before):
            pathlib.Path(path).unlink(missing_ok=True)


CASES = ('alone', 'allowed', 'stranger', 'power_off', 'life', 'crash', 'hang', 'hang_locked',
         'no_radio')


def main():
    p = argparse.ArgumentParser(description='A RAM image that gives the watch back.')
    for name in ('bridge', 'jbm', 'image', 'dir'):
        p.add_argument(f'--{name}', required=True)
    p.add_argument('--record', required=True, type=lambda s: int(s, 0))
    p.add_argument('--lease', required=True, type=int)
    p.add_argument('--life', required=True, type=int)
    p.add_argument('--fault-at', required=True, type=int)
    p.add_argument('case', choices=CASES)
    args = p.parse_args()
    log = pathlib.Path(args.dir) / f'ram_lease_{args.case}.log'
    try:
        with open(log, 'w', encoding='utf-8', errors='replace') as f:
            asyncio.run(test(args, f))
    except BaseException:
        print(log.read_text(encoding='utf-8', errors='replace'))
        raise
    print(f'ram_lease: {args.case} passed')


if __name__ == '__main__':
    sys.exit(main())
