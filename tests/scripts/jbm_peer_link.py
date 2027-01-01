#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
"""
The one client that a JBM for tests lets in with nobody at the watch (CONFIG_JANUS_LINK_TEST_PEER,
docs/architecture/link-session.md), end to end: JBM in QEMU on a watch of a model it does not know,
and two clients with radios of their own (tools/companion/phone.py). For the CTest
qemu_link_peer_jbm:

  jbm_peer_link.py --bridge BRIDGE --jbm BUILD --dir DIR --record OFF

BUILD is that of a JBM with jbm/boards/mps2_chain.conf, mps2_radio.conf and
tests/support/link_peer.conf, and with mps2_chain.overlay and tests/e2e/radio.overlay: nothing typed
on its console answers anything. One client is at another address than the option's. It is asked
about on the screen, a finger says no, and the watch is none that JBM stays on. The option's client
is let in with nobody answering, and counts as one that a person let in: JBM stays. Then the watch
hangs, and its watchdog resets it. JBM waits without an end, and the client is let in again.

The consoles go to DIR/jbm_peer_link.log, which is printed if it fails. Ends with 77, for CTest a
test skipped, where this Python has no Bumble.
"""

import argparse
import asyncio
import importlib.util
import os
import pathlib

HERE = pathlib.Path(__file__).resolve().parent


def module(name):
    """A script beside this one."""
    spec = importlib.util.spec_from_file_location(name, HERE / f'{name}.py')
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


# Ends with 77 where there is no Bumble
ram_image_link = module('ram_image_link')
companion_link, chain = ram_image_link.companion_link, ram_image_link.chain
phone, session = companion_link.phone, companion_link.link_session
Page, check = companion_link.Page, companion_link.check

NAME = 'Janus Boot Manager'
# "Don't allow" on the question's screen
NO = (112, 251)


async def start(board, watch, waits):
    """JBM from the slot that the watch's boot loader starts, until it waits for a client."""
    slot, _ = watch.next()
    watch.flash.started_from(watch.flash.slot(slot)[0])
    await board.start(os.path.join(board.args.jbm, 'zephyr/zephyr.elf'))
    # These two come from two threads, in any order
    board.console.seen = 0
    await board.console.until(f'jbm: waiting for the web page, {waits}')


async def ask(board, p):
    """A client that JBM knows nothing of asks. The page, and the number it shows."""
    _, page = await ram_image_link.find(p, NAME)
    return page, await page.ask()


async def refused(board, watch, p):
    """The user is asked on the screen, and says no."""
    page, number = await ask(board, p)
    await board.console.send('screen')
    shown = await board.console.until('^screen: (.*)')
    check('the question, with the same six digits', shown[1], f'client_ask 0% {number}')
    # Longer than the option takes
    await board.console.sleep(2)
    await board.console.send('screen')
    shown = await board.console.until('^screen: (.*)')
    check('the same 2 s later', shown[1], f'client_ask 0% {number}')
    for finger in ('p %d %d' % NO, 'r'):
        board.console.process.stdin.write(f'{finger}\n'.encode())
        await board.console.process.stdin.drain()
        await board.console.sleep(0.1)
    try:
        await page.allowed()
    except session.Refused as no:
        check('the answer', str(no), 'SESSION: 11')
    else:
        raise AssertionError('allowed after a no')
    check('who is refused is let go', await page.link.over(), companion_link.ENDED_BY_WATCH)
    check('JBM stays on this watch', chain.stays(watch), False)
    # The rest after a question
    await board.console.sleep(3)


async def let_in(board, watch, p):
    """The option's client, with nobody answering."""
    page, _ = await ask(board, p)
    check('the seconds the key is kept', await page.allowed(), 600)
    await board.console.until('a client is allowed: the count of starts cleared')
    await board.console.until('jbm: menu published')
    info = await page.request(Page.DEVICE_INFO, b'\0')
    check('the program', info[28:60].startswith(NAME.encode() + b' '), True)
    check('JBM stays on this watch', chain.stays(watch), True)
    check('starts that did not come up', watch.flash.count(), 0)


async def test(args, log):
    address, other = companion_link.peer('tests/support/link_peer.conf')
    air = await phone.Air().open()
    board = ram_image_link.Board(args, air, log, 'jbm_peer_link.bin')
    watch = chain.Watch(argparse.Namespace(
        command='jbm_peer', programs={}, flash=board.flash.path, record=args.record, out=args.dir,
        tables=args.jbm))
    try:
        chain.just_put(watch, 'A', 'unknown', 'ultra')
        mine = await phone.Phone('client', public=address).start(air)
        stranger = await phone.Phone('stranger', public=other).start(air)
        await start(board, watch, r'\d+ s')
        await refused(board, watch, stranger)
        await let_in(board, watch, mine)
        await board.console.send('stall')
        await board.console.until('has not checked in')
        await board.ended(0)
        await start(board, watch, 'without an end: a client was allowed here')
        await let_in(board, watch, mine)
        await board.off()
        check('times it was let in by the option',
              len([line for line in board.said if companion_link.LET_IN in line]), 2)
        check('the address on the console',
              [line for line in board.said if address.lower() in line.lower()], [])
    finally:
        await board.close()
        await air.close()
        for path in (board.flash.path, board.flash.reg):
            pathlib.Path(path).unlink(missing_ok=True)


def main():
    p = argparse.ArgumentParser(description='The one client that a JBM for tests lets in.')
    for name in ('bridge', 'jbm', 'dir'):
        p.add_argument(f'--{name}', required=True)
    p.add_argument('--record', required=True, type=lambda s: int(s, 0))
    args = p.parse_args()
    log = pathlib.Path(args.dir) / 'jbm_peer_link.log'
    try:
        with open(log, 'w', encoding='utf-8', errors='replace') as f:
            asyncio.run(test(args, f))
    except BaseException:
        print(log.read_text(encoding='utf-8', errors='replace'))
        raise
    print('jbm_peer_link: passed')


if __name__ == '__main__':
    main()
