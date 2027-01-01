#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
"""
Which JBM is beside JanusOS, as the web page hears it (docs/architecture/link-session.md,
"DEVICE_INFO"), end to end: a JBM and JanusOS in QEMU, start after start on one flash file as on a
watch, and a page with a radio of its own (tools/companion/phone.py). For the CTest
qemu_link_page_jbm:

  jbm_version_link.py --bridge BRIDGE --jbm BUILD --firmware ELF --dir DIR --record OFF

BUILD is that of a JBM of the boot chain's tests (jbm/boards/mps2_chain.conf and .overlay). Its own
program is what the watch has in slot A, as the watch's own update puts it there: it starts, takes
the watch over, and later updates itself into slot B (jbm/tests/boot_chain.py). JanusOS is to say
the version that this JBM says of itself, and then the new one's.

The consoles go to DIR/companion_jbm_version.log, which is printed if it fails. Ends with 77, for CTest a
test skipped, where this Python has no Bumble.
"""

import argparse
import asyncio
import contextlib
import importlib.util
import io
import os
import pathlib
import re
import shutil

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def module(path):
    spec = importlib.util.spec_from_file_location(path.stem, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


# Ends with 77 where there is no Bumble
companion_link = module(HERE / 'companion_link.py')
chain = module(ROOT / 'jbm/tests/boot_chain.py')
phone, check, Page = companion_link.phone, companion_link.check, companion_link.Page

# DEVICE_INFO_RSP (dfu/info.c): version 6 ends where version 7's field begins
V6, V7 = 962, 1010
# The version of the JBM that the update brings, which has none itself (tools/webota/record.mjs)
NEW = '0.0.3-7654321'


def boot_manager(info):
    """What the page's side makes of an answer: the version, or None for one that is not known."""
    check('the version of the answer and its length', (info[2], info[3], len(info)), (7, 0, V7))
    companion_link.is_janus(info)
    text, _, rest = info[V6:].partition(b'\0')
    check('nothing past the text', rest.strip(b'\0'), b'')
    return text.decode() or None


class Test:
    def __init__(self, args, air, log):
        self.args, self.air, self.log = args, air, log
        out = pathlib.Path(args.dir) / 'jbm_version'
        shutil.rmtree(out, ignore_errors=True)
        out.mkdir()
        elf = os.path.join(args.jbm, 'zephyr/zephyr.elf')
        self.board = chain.Watch(argparse.Namespace(
            command='jbm_version', bridge=args.bridge, programs={'A': elf, 'B': elf},
            flash=str(out / 'flash.bin'), record=args.record, out=str(out), tables=args.jbm,
            start_from=None))
        self.out = out

    def jbm(self, what, *args):
        """Starts of JBM's, which boot_chain.py says a line of each of."""
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            result = what(self.board, *args)
        print(said.getvalue(), end='', file=self.log)
        return result

    def take(self):
        """A watch that the JBM of the build has taken over from slot A. What it says it is."""
        w = self.board
        self.jbm(chain.just_put)
        program = (pathlib.Path(self.args.jbm) / 'zephyr/zephyr.bin').read_bytes()
        w.flash.write(w.flash.slot('A')[0], program.ljust(-len(program) % chain.BLOCK +
                                                          len(program), b'\xff'))
        s = self.jbm(chain.Watch.start)
        said = re.search(r'jbm: Janus Boot Manager (\d\S*)$', s.text, re.M)
        s.expect(s.up() and said, 'JBM is not up, or does not say its version')
        s = self.jbm(chain.Watch.start, chain.TAKE)
        s.expect(s.has(chain.TAKEN) and w.flash.taken(), 'not taken over')
        w.fix('A')
        return said[1]

    async def janus(self, what, asked, *more, known=()):
        """JanusOS on the same flash, and what the page is told: at once, nothing or one of known,
        and once JanusOS has looked."""
        print(f'  {what}')
        w = phone.Watch(self.air, self.args.bridge, self.args.firmware, self.board.flash.path,
                        self.log)
        w.args[1:1] = more
        try:
            await w.start()
            p = await phone.Phone('page', 'F0:F1:F2:F3:F4:01').start(self.air)
            page = await Page(await p.connect(await p.scan(phone.SERIAL))).open()
            first = await page.plain(Page.DEVICE_INFO, b'\0')
            told = await w.until(r'boot: (beside JBM (\S+)|the version of JBM is not known)')
            check('JanusOS found', told[2], asked)
            # The page is trusted, and asks again, as it always does
            await page.resume()
            last = await page.request(Page.DEVICE_INFO, b'\0')
            check('the page is told', boot_manager(last), asked)
            # The first did not wait for it: it came without, or with it if it was known already. And
            # all that a page of before version 7 reads is the same in both
            check('before that', boot_manager(first) in (None, *known), True)
            check('of version 6', first[:V6] == last[:V6], True)
            check('errors on the console',
                  [line for line in w.lines if companion_link.trouble(line)], [])
            return w
        finally:
            await w.stop()


async def test(args, log):
    air = await phone.Air().open()
    t = Test(args, air, log)
    try:
        version = t.take()
        print(f'  JBM {version} has taken the watch over')
        # Without /sys the screen has the recovery view, and the first frame of the UI never comes:
        # it looks all the same, but as late as that
        w = await t.janus('JanusOS without its system files', version, '--no-sys')
        check('it looked once the UI had had its time',
              await w.when('beside JBM') - await w.when('showing the recovery screen') > 9, True)
        await t.janus('JanusOS', version, known=(version,))
        # JBM's update, received by it, started on trial and confirmed: slot B's by the backup table.
        # As its sender's is a program without a version, there is none, and not slot A's
        t.jbm(chain.update, 'B')
        await t.janus('JanusOS after an update of JBM to one that says no version', None)
        chain.give_version(t.board, 'B', NEW)
        t.jbm(chain.nothing_more, 'B')
        await t.janus('JanusOS after an update of JBM', NEW, known=(NEW,))
    finally:
        await air.close()
    shutil.rmtree(t.out)


def main():
    p = argparse.ArgumentParser(description='Which JBM is beside JanusOS, as the web page hears it.')
    for name in ('bridge', 'jbm', 'firmware', 'dir'):
        p.add_argument(f'--{name}', required=True)
    p.add_argument('--record', required=True, type=lambda s: int(s, 0))
    args = p.parse_args()
    log = pathlib.Path(args.dir) / 'companion_jbm_version.log'
    try:
        with open(log, 'w', encoding='utf-8', errors='replace') as f:
            asyncio.run(test(args, f))
    except BaseException:
        print(log.read_text(encoding='utf-8', errors='replace'))
        raise
    print('jbm_version_link: passed')


if __name__ == '__main__':
    main()
