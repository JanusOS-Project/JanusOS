#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The life of a watch, with the real programs at both ends of the link: the web page's library that
# installs and updates (janus-webota, lib/), and JBM and JanusOS in QEMU with a radio
# (docs/development/testing.md, "The life of a watch").
#
#   flows.py --builds DIR --webota DIR --out DIR [--page new|original] [--seed N] [--count N]
#            [--part I/N] [-j N] [--keep] [-v] CASE...|quick|long
#
#   --builds  the builds, e2e-jbm, -jbm-next, -jbm-hang, -janus, -janus-next, -janus-crash and
#             -janus-hang in it, the HK10 Pro Max's, and the ULTRA3's, e2e-ultra3-jbm, -jbm-next,
#             -janus and -janus-next (.github/ci.sh, e2e)
#   --webota  a checkout of janus-webota, which is only read
#   --out     where each case has a directory of its own: the consoles, what happened, and the flash
#             file if it went wrong or with --keep; and what is made of the builds once
#   --page    the page of tools/webota/ in place of the library, with the same buttons
#   --seed    of the random cuts of long, --count how many of them for each flow
#   --part    every Nth of the cases, from the Ith on: 1/4 to 4/4 are all of them
#   -j        so many cases at a time, each in a process of its own
#   -v        what happens, as it does; case.log in the case's directory has it in any case
#
# Prints "e2e: CASE passed", or what went wrong; exits 0 or 1. --list has the cases. Each is of an
# HK10 Pro Max, and with ultra3- before its name of an HK10 ULTRA3: any that needs no more than the
# builds there are for it. A case with a cut in it is named by where it is, and can be had again by
# its name:
#
#   cut:FLOW:HOW:POINT       case.py's cut(); FLOW is first, update, code or self
#   write:FLOW:PLACE:N       the power goes in the Nth write or erase of a part of the flash
#   most:FLOW:PLACE          there are no more of them than the N the long set goes to

import argparse
import asyncio
import concurrent.futures
import math
import os
import random
import subprocess
import sys
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import browser  # noqa: E402,F401: puts tools/companion on the path
import phone  # noqa: E402
import watch  # noqa: E402
from bumble import att, hci  # noqa: E402
from case import ERROR, MENU, PROMAX, ULTRA3, WAITING, Case, Setup, expect  # noqa: E402
from watch import BLOCK, PAGE, boot_chain, simnand  # noqa: E402

PACKET = 2048
OTHER_MODEL = 'hk10promaxplus'


# ---- 1. a watch that has just got JBM

async def case_first_a(c):
    """JBM in slot A: no backup, taken over, JanusOS installed, started on trial and confirmed."""
    await c.first()


async def case_first_b(c):
    """The same with JBM in slot B, where the watch's own update puts it every other time."""
    await c.first('B')


async def case_first_backup(c):
    """A backup first, whose file has to be the flash file it was read from; then the install."""
    await c.first(backup=lambda: back_up(c))


async def back_up(c):
    path = os.path.join(c.out, 'watch.jnsbk')
    before = c.chip.state()
    expect(await c.page.press('backup', path=path), 'the page does not let a backup be made')
    ended = await c.end('backup', 1200)
    expect(ended is None, f'the backup failed: {ended}')
    c.unchanged(before, 'the backup is over')
    other = watch.Chip(os.path.join(c.out, 'restored.bin'), c.setup.layout)
    simnand.main(['simnand', other.path, 'new'])
    simnand.main(['simnand', other.path, 'import', path])
    mine, its = c.chip.chip(), other.chip()
    expect(mine == its, f'the backup is not the flash: {len(mine)} pages written, {len(its)} in it')
    c.log(f'the backup is the flash file, {len(mine)} pages of it written')
    other.remove()
    os.remove(path)


async def case_vendor_back(c):
    """Back to the watch's own firmware before the takeover, by JBM's menu over the link."""
    c.vendor()
    before = c.chip.state()
    await c.open()
    c.watch.on()
    await c.at_menu()
    await c.page.press('answer-restore-item')
    await c.facts(lambda f: f.get('view') and f['view']['screen'] != MENU, 10, 'the question')
    await c.page.press('answer-restore')
    await vendor(c)
    await c.off()
    c.given_back(before)


async def vendor(c):
    """Until the watch runs its own firmware again."""
    end = time.monotonic() + 60
    while c.watch.state == watch.ON:
        await asyncio.sleep(0.1)
        expect(time.monotonic() < end, 'the watch does not leave JBM')
    expect(c.watch.state == watch.VENDOR, f'the watch is {c.watch.state}, {c.watch.why}')


async def case_vendor_torn(c):
    """
    A JBM that no page is let into, on a backup table that does not read: the watch goes back to its
    own firmware, the slot JBM is in, either one, told by its real bytes there.
    """
    for jbm in 'AB':
        c.vendor(jbm)
        c.chip.tear(BLOCK + boot_chain.vendor_watch.INFO_OFFSET)
        c.chip.set_count(boot_chain.START_LIMIT)
        before = len(c.watch.starts)
        c.watch.on()
        await vendor(c)
        expect(len(c.watch.starts) == before + 1, 'more than the one start past the limit')
        expect(c.chip.loader() == (boot_chain.other(jbm), 'backup'),
               f'the boot loader goes by {c.chip.loader()}')
        c.kept()


async def case_busy(c):
    """
    A client that writes without end while the watch asks for the interval it prefers, 5 s after
    the connection: the answers of the watch's controller are behind that (phone.Radio.behind).
    """
    client = await writer(c)
    link = await client.connect(await client.scan(phone.SERIAL))
    # What every connection begins with is over
    await c.watch.until('link: .* PHY', 20)
    writing = asyncio.create_task(writes(client, link.connection))
    await c.watch.until('LE interval=12 ', 20)
    await still_up(c, link, writing)


async def case_hasty(c):
    """
    One that writes from the moment it is connected, while the watch asks for longer packets and
    the 2M PHY, and that wants another interval itself just then, on the link layer.
    """
    client = await writer(c)
    writing = []
    client.device.on('connection', lambda connection: writing.append(
        asyncio.create_task(writes(client, connection))))

    async def wants():
        while not any(isinstance(command, hci.HCI_LE_Set_PHY_Command)
                      for command in c.watch.controller.radio.late):
            await asyncio.sleep(0.001)
        c.watch.controller.radio.ask_interval(24)
    link, _ = await asyncio.gather(client.connect(await client.scan(phone.SERIAL)),
                                   phone.within(20, wants(), 'the watch to ask for the 2M PHY'))
    await c.watch.until('LE interval=24 ', 20)
    await still_up(c, link, writing[0])


async def writer(c):
    """JBM up, its controller slow to answer, and the client."""
    c.watch.behind = 0.3
    c.vendor()
    c.watch.on()
    return await phone.Phone('Writer', address='F0:F1:F2:F3:F4:F6').start(c.air)


async def writes(client, connection):
    """Of the name in GAP's service, which the watch lets nobody write: all it does is to come."""
    pdu = bytes(att.ATT_Write_Command(attribute_handle=3, attribute_value=bytes(200)))
    queue = client.device.host.le_acl_packet_queue
    while True:
        for _ in range(16 - queue.pending):
            client.device.send_l2cap_pdu(connection.handle, att.ATT_CID, pdu)
        await asyncio.sleep(0.001)


async def still_up(c, link, writing):
    writing.cancel()
    await link.disconnect()
    await c.open()
    await c.at_menu()
    expect(len(c.watch.starts) == 1, 'JBM did not get through it in one start')


# ---- 2. JanusOS updated from JanusOS

async def case_update(c):
    """JanusOS updated from JanusOS into slot B, its /sys another, then back into slot A."""
    await c.taken_over()
    await c.open()
    c.watch.on()
    slots = []
    for name in ('janus-next', 'janus'):
        await c.pick(name)
        await c.user('install', name)
        await c.confirmed()
        await c.off()
        slots.append(c.installed(name))
        c.watch.on()
    expect(slots == ['B', 'A'], f'the updates went into {slots}')
    await c.user('install', 'janus')


async def case_update_code(c):
    """JanusOS's program alone, over the /sys there, from a phone whose address changes."""
    await begin(c, 'code', private=True)
    await c.user('install', 'janus-next')
    await end(c, 'code')


# ---- 3. JBM updated by JBM

async def case_self(c):
    """
    JBM updated by JBM into slot B, then back into slot A by an older one, which the page sends only
    if it is the user's own file; JanusOS stays as it is.
    """
    await c.taken_over()
    await c.open()
    c.watch.on()
    for name, slot in (('jbm-next', 'B'), ('jbm', 'A')):
        await c.pick(jbm=name)
        if name == 'jbm':
            # The page of tools/webota/ has no list of releases, and no such rule
            if c.page.loaded['which'] != 'original':
                await c.at_janus()
                await c.press('to-jbm')
                await c.at_menu()
                await closed(c, 'self-update', 'jbm-newest')
            await c.pick(jbm=name, own=True)
        await c.user('self-update', name)
        await c.off()
        c.installed('janus', name)
        expect(c.chip.loader()[0] == slot, f'{name} is not in slot {slot}')
        # The update back writes slot A
        c.fixed.pop('jbm_a', None)
        c.watch.on()
    # And JanusOS starts
    await c.confirmed()


async def case_self_mend(c):
    """
    JBM in slot B, the power gone in the middle of its update into slot A, which the table at 0x0
    runs: JBM of slot B puts itself there at its next start, and the update goes in after.
    """
    await c.taken_over()
    c.fixed.pop('jbm_a')
    c.watch.arm('jbm-next', 100, 'at', *c.setup.layout['jbm_a'])
    await c.open()
    c.watch.on()
    await c.pick(jbm='jbm-next')
    await c.user('self-update', 'jbm-next')
    expect(c.watch.cuts == 0, 'slot A written before its update')
    # An older one
    await c.pick(jbm='jbm', own=True)
    await c.press('self-update')
    await c.until(lambda: c.watch.cuts == 1, 60, 'the cut')
    await c.confirmed()
    await c.off()
    c.installed('janus', 'jbm-next')
    expect(c.chip.program(c.programs.values(), c.chip.jbm_slots['A'][0]).name == 'jbm-next',
           'slot A is not the JBM of slot B')
    c.watch.on()
    await c.user('self-update', 'jbm')
    await c.off()
    c.installed('janus', 'jbm')
    expect(c.chip.loader()[0] == 'A', 'jbm is not in slot A')


# ---- 4. a JanusOS that does not come up

async def case_repair_first(c):
    """The first JanusOS crashes at each start: JBM's menu, from which a good one is installed."""
    c.vendor()
    await c.open()
    c.watch.on()
    await c.at_menu()
    await does_not_come_up(c, 'janus-crash', 'install')
    await repaired(c)


async def case_repair_update(c):
    """
    An update hangs at each start, its /sys written over the one of the JanusOS before it, which can
    not be gone back to: JBM's menu, from which a good one is installed.
    """
    await c.taken_over()
    await c.open()
    c.watch.on()
    await c.at_janus()
    await does_not_come_up(c, 'janus-hang', 'update')
    await repaired(c)


async def case_repair_back(c):
    """An update of the program alone crashes at each start: the JanusOS before it starts again."""
    await c.taken_over()
    await c.open()
    c.watch.on()
    await c.at_janus()
    await c.pick('janus-crash', kind='code')
    before = len(c.watch.starts)
    ended = await c.press('update')
    expect(ended is None, f'the update failed: {ended}')
    await c.until(lambda: len(c.watch.starts) > before + 1 and
                  c.watch.starts[-1].program.name == 'janus', 120, 'the JanusOS before it')
    await c.confirmed()
    await c.off()
    c.installed('janus')
    c.watch.on()
    await c.pick('janus-next')
    await c.user('install', 'janus-next')
    await c.confirmed()
    await c.off()
    c.installed('janus-next')


async def does_not_come_up(c, name, action):
    """`name` installed, and given up by JBM, which stays in its menu."""
    await c.pick(name)
    ended = await c.press(action)
    expect(ended is None, f'the {action} failed: {ended}')
    await c.until(lambda: c.watch.starts[-1].program.name == name, 60, f'{name} started')
    first = c.watch.starts[-1].number
    f = await c.at_menu(180)
    tried = sum(s.program.name == name for s in c.watch.starts[first - 1:])
    c.log(f'{name} given up after {tried} starts: {f["view"]}')
    expect(not f['view']['canBoot'], f'{name} would be started again')


async def repaired(c):
    await c.pick('janus')
    await c.user('install', 'janus')
    await c.confirmed()
    await c.off()
    c.installed('janus')


async def case_repair_jbm(c):
    """
    A JBM that hangs on trial: the one before it gives it up and starts JanusOS as ever, and takes a
    good one.
    """
    await c.taken_over()
    await c.open()
    c.watch.on()
    await c.pick(jbm='jbm-hang')
    await c.at_janus()
    await c.press('to-jbm')
    await c.at_menu()
    await c.press('self-update')
    await c.until(lambda: any(s.program.name == 'jbm-hang' for s in c.watch.starts), 60,
                  'jbm-hang started')
    await c.until(lambda: c.watch.starts[-1].program.name == 'janus', 60, 'JanusOS again')
    await c.confirmed()
    await c.off()
    c.installed('janus')
    expect(c.chip.record()['B']['abandoned'], 'jbm-hang is not given up')
    c.watch.on()
    await c.pick()
    await c.user('self-update', 'jbm-next')
    await end(c, 'self')
    await way_back(c)


# ---- the ways in which something is cut in the middle

# Each: what the watch is before it, the packages, what is wanted of the page, and the programs and
# the /sys there after
FLOWS = {
    'first': ('vendor', {}, ('install', 'janus'), ('janus', 'jbm', 'janus')),
    'first-b': ('vendor-b', {}, ('install', 'janus'), ('janus', 'jbm', 'janus')),
    'update': ('installed', {'janus': 'janus-next'}, ('install', 'janus-next'),
               ('janus-next', 'jbm', 'janus-next')),
    'code': ('installed', {'janus': 'janus-next', 'kind': 'code'}, ('install', 'janus-next'),
             ('janus-next', 'jbm', 'janus')),
    'self': ('installed', {'jbm': 'jbm-next'}, ('self-update', 'jbm-next'),
             ('janus', 'jbm-next', 'janus')),
}


async def begin(c, flow, which=None, **page):
    before, packages, *_ = FLOWS[flow]
    if before == 'installed':
        await c.taken_over()
    else:
        c.vendor('B' if before == 'vendor-b' else 'A')
    await c.open(which, **page)
    await c.pick(**packages)
    c.watch.on()


async def end(c, flow):
    """What the flow is for is there, and the watch comes up with it."""
    janus, jbm, sys_of = FLOWS[flow][3]
    if flow == 'self':
        await c.off()
        c.installed(janus, jbm, sys_of)
        c.watch.on()
    await c.confirmed()
    await c.off()
    c.installed(janus, jbm, sys_of)


async def sound(c, flow):
    """
    After a cut in what puts JBM in its slots, all that it falls back on is there still: that it
    comes up and installs does not show it. Its own update goes in, and there is a way back from
    that.
    """
    if flow.startswith('first'):
        c.watch.on()
        await c.user('self-update', 'jbm-next')
        await end(c, 'self')
    if flow != 'update' and flow != 'code':
        await way_back(c)


async def way_back(c):
    """
    JBM jbm-next, in slot B, has been started as often as JBM lets one hang (START_LIMIT,
    jbm/start/early_back.c): the watch goes back to the one in slot A.
    """
    c.chip.set_count(boot_chain.START_LIMIT)
    first = len(c.watch.starts)
    c.watch.on()
    await c.until(lambda: len(c.watch.starts) >= first + 3, 60, 'JanusOS, started by JBM')
    await c.confirmed()
    await c.off()
    went = [s.program.name for s in c.watch.starts[first:]]
    expect(went == ['jbm-next', 'jbm', 'janus'], f'no way back from a JBM that hangs: {went}')
    expect(c.installed('janus') and c.chip.loader() == ('A', 'backup'), 'not back in slot A')


# ---- 5. broken in the middle

async def cut(c, flow, how, point):
    await begin(c, flow)
    c.cut(how, point)
    pressed = await c.user(*FLOWS[flow][2], tries=3)
    expect(c.cut_by.reached == [point], f'{point} never came')
    c.log(f'after {how} at {point}: {pressed}')
    await end(c, flow)
    await sound(c, flow)


# The parts of the flash a power cut is made in, by name: where, and which program's start has it.
# @next is the start on trial of the program sent
def place(c, flow, name):
    part, _, program = name.partition('@')
    spans = {'backup': (BLOCK, BLOCK), 'record': c.setup.layout['boot_record'],
             'info': c.setup.layout['device_info'], 'sys': c.setup.layout['sys'],
             'copy': c.setup.layout['jbm_a'], 'jbm': c.setup.layout['jbm_b'],
             'code': c.setup.layout['code_a' if flow.startswith('first') else 'code_b']}
    return (FLOWS[flow][2][1] if program == 'next' else 'jbm'), *spans[part]


async def write(c, flow, name, nth):
    program, off, size = place(c, flow, name)
    c.watch.arm(program, nth, 'at', off, size)
    await begin(c, flow)
    await c.user(*FLOWS[flow][2], tries=3)
    await end(c, flow)
    expect(c.watch.cuts == 1, f'{program} makes fewer than {nth} writes and erases in {name}')
    await sound(c, flow)


async def most(c, flow, name):
    """The flow makes no more writes in a place than WRITES has: none is left out of the cuts."""
    writes = WRITES[flow][name]
    program, off, size = place(c, flow, name)
    c.watch.arm(program, writes + 1, 'at', off, size)
    await begin(c, flow)
    await c.user(*FLOWS[flow][2], tries=3)
    await end(c, flow)
    expect(c.watch.cuts == 0, f'{program} makes more than {writes} writes and erases in {name}')


async def case_takeover_cuts(c):
    """
    The power gone in every write and erase of the takeover in turn, JBM in slot A: after none of
    them is there a watch that does not start a whole JBM, by itself, and get the takeover done.
    """
    for nth in range(1, TAKEOVER + 1):
        expect(not await takeover_cut(c, 'A', nth), f'the takeover is over before write {nth}')
    # No write left out: the next one is the install's own
    expect(await takeover_cut(c, 'A', TAKEOVER + 1), f'more writes than {TAKEOVER} of the takeover')


async def case_takeover_cuts_b(c):
    """
    The same with JBM in slot B, which the takeover copies into slot A: of the copy's pages the
    first and the last ones and one in the middle, of all else every write and erase.
    """
    size = len(c.programs['jbm'].image)
    erases, pages = math.ceil(size / BLOCK), math.ceil(size / PAGE)
    first, last = BEFORE_COPY + erases + 1, TAKEOVER + erases + pages
    for nth in [*range(1, first), first, first + 1, first + pages // 2, first + pages - 2,
                first + pages - 1, *range(first + pages, last + 1)]:
        expect(not await takeover_cut(c, 'B', nth), f'the takeover is over before write {nth}')
    expect(await takeover_cut(c, 'B', last + 1), f'more writes than {last} of the takeover')


async def takeover_cut(c, jbm, nth):
    """
    An install on a watch that has just got JBM, the power gone in JBM's nth write or erase; then the
    watch, by itself or asked for it again, up to its wait for JanusOS, all of it JBM's. Whether the
    takeover was over when the power went.
    """
    c.watch.arm('jbm', nth)
    c.vendor(jbm)
    first, cuts = len(c.watch.starts), c.watch.cuts
    await c.open()
    await c.pick()
    c.watch.on()
    await c.at_menu()
    await c.page.press('install')
    await c.until(lambda: c.watch.cuts > cuts, 60, f'the cut in write {nth}')
    said = [text for s, text in c.watch.lines if s is c.watch.starts[first]]
    c.log(f'write {nth}: {next(text for text in said if "nand: power cut" in text)}')
    while True:
        # At the wait the page may have begun to send
        f = await c.facts(lambda f: f.get('view') and f['view']['screen'] in (WAITING, ERROR) or
                          not f.get('task') and (f['conn'] == 'off' or f.get('view') and
                                                 f['view']['screen'] == MENU),
                          60, 'JBM after the cut')
        if f['conn'] == 'off':
            await c.connect()
            continue
        expect(f['view']['screen'] != ERROR, f'an error screen: {f["view"]}')
        if f['view']['screen'] == WAITING:
            break
        await c.page.press('install')
    await c.off()
    c.boots()
    c.kept()
    await c.page.close()
    c.page = None
    return any('jbm_takeover: done' in text for text in said)


# The messages each flow's cuts are at, whatever the seed, and how many packets its images have
def points(setup, flow):
    images = {'hcpu': math.ceil(len(setup.programs['janus'].image) / PACKET),
              'jbm': math.ceil(len(setup.programs['jbm'].image) / PACKET), 'sys': 3500}
    images = {n: images[n] for n in {'first': ('hcpu', 'sys'), 'update': ('hcpu', 'sys'),
                                     'code': ('hcpu',), 'self': ('jbm',)}[flow]}
    fixed = ['init', 'ctrl', 'ctrl-rsp', 'ctrl-end', 'start-rsp', 'packet-rsp.20', 'end-rsp',
             'done', 'done+', 'done-rsp']
    for name, count in images.items():
        fixed += [f'{name}-start', name, f'{name}.{count // 2}+', f'{name}-end', f'{name}-end+']
    if flow != 'self':
        fixed += ['answer', 'answer+', 'answer-rsp']
    if flow != 'first':
        fixed += ['reboot', 'reboot+', 'reboot-rsp']
    return fixed, images


HOWS = ('lost', 'page-late', 'watch-late', 'stop', 'reload', 'power')
# What stop cannot be pressed at: the watch restarts, or nothing is under way that it could stop
NO_STOP = ('answer', 'answer+', 'answer-rsp', 'reboot', 'reboot+', 'reboot-rsp', 'done+',
           'done-rsp')
# The writes and erases a flow makes in each part of the flash that a watch cannot do without, and
# no more of them: most:FLOW:PLACE holds that
WRITES = {'first': {'info': 2, 'record': 7, 'backup': 8, 'record@next': 2},
          'first-b': {'record': 7, 'backup': 8},
          'code': {'record': 2, 'record@next': 1},
          'self': {'record': 2, 'record@next': 1, 'backup@next': 8}}
# And those of the whole takeover, JBM in slot A: the boot record's block, its first page and PREPARED,
# the device info's two, the record's IMAGE_OK, the backup table's eight, the record's CONFIRMED. From
# slot B the copy into slot A comes after the first five
TAKEOVER, BEFORE_COPY = 15, 5


def long_cases(setup, seed, count):
    """Each kind of cut at each point, and as many again at random messages and writes."""
    names = []
    for flow in FLOWS:
        for name, writes in WRITES.get(flow, {}).items():
            names += [f'write:{flow}:{name}:{n}' for n in range(1, writes + 1)]
            names.append(f'most:{flow}:{name}')
        some = random.Random(f'{seed}/{flow}')
        # Where JBM is matters to the takeover alone, which copies it from slot B
        if flow == 'first-b':
            names += [f'write:{flow}:copy:{some.randint(1, 300)}' for _ in range(count)]
            continue
        fixed, images = points(setup, flow)
        for i, point in enumerate(fixed):
            # Each way at every point would be thousands: they take turns, all of them for the
            # program alone, whose run is short
            for k, how in enumerate(HOWS):
                if how == 'stop' and point in NO_STOP:
                    continue
                if flow in ('code', 'self') or (i + k) % 3 == 0:
                    names.append(f'cut:{flow}:{how}:{point}')
        for _ in range(count):
            image = some.choice(sorted(images))
            nth, whole = some.randint(1, images[image]), some.choice(('', '+'))
            names.append(f'cut:{flow}:{some.choice(HOWS)}:{image}.{nth}{whole}')
        part = {'first': ('code', 540), 'update': ('sys', 3700), 'code': ('code', 540),
                'self': ('jbm', 300)}[flow]
        names += [f'write:{flow}:{part[0]}:{some.randint(1, part[1])}' for _ in range(count)]
    return names


# ---- 6. what the watch refuses

async def at_jbm(c, taken_over):
    """At JBM's menu, on a watch taken over or not yet, with good packages."""
    if taken_over:
        await c.taken_over()
    else:
        c.vendor()
    await c.open()
    await c.pick()
    c.watch.on()
    if taken_over:
        await c.at_janus()
        await c.press('to-jbm')
    await c.at_menu()


async def closed(c, action, reason):
    """The page does not let it be pressed, for that reason."""
    expect(not await c.page.press(action), f'the page lets {action} be pressed')
    why = await c.why(action)
    expect(why and why['reason'] == reason, f'{action} is not closed by {reason}: {why}')


async def refused(c, action, reason):
    """
    The action does not begin, by the page's rules, and without them by the watch's: for that reason
    both times, and not a byte of the flash another.
    """
    before = c.chip.state()
    await closed(c, action, reason)
    # The same page without its rules
    await c.page.reload(strict=False)
    await c.at_menu()
    await fails(c, action, reason)
    c.unchanged(before, f'{action} was refused')
    await c.page.reload(strict=True)
    await c.at_menu()


async def battery(c, percent, how='charging'):
    """The battery at percent, on the charger or, how '', off it; and the page sees it."""
    await c.watch.tell(f'battery {percent} {how}')
    await c.facts(lambda f: f.get('view') and f['view']['battery'] is not None and
                  abs(f['view']['battery'] - percent) <= 1 and
                  f['view']['charging'] == (how != ''), 20, f'the page to see {percent}% {how}')


async def power(c, actions):
    for percent, how, reason in ((80, '', 'charger'), (48, 'charging', 'battery-low')):
        await battery(c, percent, how)
        for action in actions:
            await refused(c, action, reason)
    await battery(c, 80)


async def case_refuse_power_first(c):
    """Off the charger, or below 50%: no takeover, by the page's rules nor by the watch's."""
    await at_jbm(c, False)
    await power(c, ['install'])
    await c.user('install', 'janus')
    await end(c, 'first')


async def case_refuse_power(c):
    """The same of the updates of JanusOS and of JBM on a watch taken over."""
    await at_jbm(c, True)
    await power(c, ['install', 'self-update'])
    await c.off()
    c.installed('janus')


# Once JBM is asked for an install it gives the other slot up for it in the boot record, and only
# then hears of the package (jbm/session/menu.c)
ASKED = ('boot_record',)


async def case_refuse_model(c):
    """
    A package for the other watch, which only the page can tell; and a page the other watch is
    picked at, by the page's rules and by the watch's: nothing is written.
    """
    await at_jbm(c, True)
    other = c.package('install', 'janus-next', OTHER_MODEL)
    before = c.chip.state()
    await c.page.pick('install', other)
    await closed(c, 'install', 'package-model')
    await c.page.reload(model=OTHER_MODEL)
    await c.at_menu()
    await closed(c, 'install', 'model-other')
    await c.page.reload(strict=False, blind=True)
    await c.at_menu()
    await fails(c, 'install', 'wrong-watch')
    c.unchanged(before, 'the page of another watch was refused', but=ASKED)


async def case_refuse_foreign(c):
    """
    The JanusOS and the JBM of the watch with another screen: refused by the page, by the watch the
    package is for and by the one picked, and by JBM, once it is told which was picked. Its JBM in a
    package that says it is for this watch goes in, and gives up by itself: JBM stays what it was.
    """
    other = PROMAX if c.model is ULTRA3 else ULTRA3
    await at_jbm(c, True)
    before = c.chip.state()
    actions = {'install': ('install', f'{other.name}-janus'),
               'self-update': ('self-update', f'{other.name}-jbm')}
    for action, package in actions.items():
        await c.page.pick(action, c.package(*package))
        await closed(c, action, 'package-model')
    await c.page.reload(model=other.key)
    await c.at_menu()
    for action in actions:
        await closed(c, action, 'model-other')
    await c.page.reload(strict=False, blind=True)
    await c.at_menu()
    for action in actions:
        await fails(c, action, 'wrong-watch')
    c.unchanged(before, 'the packages of another watch were refused', but=ASKED)
    await c.page.reload(model=c.model.key, strict=True, blind=False)
    await c.at_menu()
    foreign = f'{other.name}-jbm'
    await c.page.pick('self-update', c.package('self-update', foreign, c.model.key), own=True)
    first = len(c.watch.starts)
    ended = await c.press('self-update')
    expect(ended is None, f'{foreign} was not taken: {ended}')
    await c.until(lambda: c.watch.starts[-1].program.name == 'janus', 60, 'JanusOS again')
    await c.confirmed()
    await c.off()
    went = [s.program.name for s in c.watch.starts[first:]]
    expect(went == [foreign, 'jbm', 'janus'], f'not given up at once: {went}')
    expect(c.chip.record()['B']['abandoned'], f'{foreign} is not given up in the record')
    c.installed('janus')


async def case_ultra3_jbm_foreign(c):
    """
    An ULTRA3 whose own update has put the JBM of the Pro Max on it, in slot A: the page says so, and
    neither it nor that JBM installs anything; the watch goes back to its own firmware, whose next
    update puts the right JBM there, and then JanusOS is installed.
    """
    await jbm_foreign(c, 'A')


async def case_ultra3_jbm_foreign_b(c):
    """The same with that JBM in slot B."""
    await jbm_foreign(c, 'B')


NEEDS_ITS_OWN = 'HK10 ULTRA3 needs a boot manager of its own.'


async def jbm_foreign(c, jbm):
    c.vendor(jbm, 'promax-jbm')
    before = c.chip.state()
    # That JBM cannot light this watch's screen
    c.dark = True
    await c.open()
    await c.pick()
    c.watch.on()
    f = await c.at_menu()
    expect([bad['reason'] for bad in f['bad']] == ['jbm-foreign'] and f['model'] == 'unknown',
           f'the page does not know the JBM of another watch: {f["model"]}, {f["bad"]}')
    expect(f['view']['why'] == NEEDS_ITS_OWN,
           f'the menu says {f["view"]["why"]}')
    c.unchanged(before, 'JBM came up on a watch it is not for')
    # The packages of this watch, and of the one the JBM is for; JBM as a main program is what
    # the watch's own firmware takes
    for whose in ('', 'promax-'):
        janus, mine = c.package('install', f'{whose}janus'), c.package('self-update', f'{whose}jbm')
        for action, path in (('send-jbm', c.package('code', f'{whose}jbm')), ('install', janus),
                             ('update', janus), ('self-update', mine)):
            await c.page.pick(action, path)
            expect(not await c.page.press(action), f'the page lets {action} be pressed')
            expect(await c.why(action), f'{action} is open')
    # Nor does JBM take them, by its menu or sent as they are, from a page that does not ask
    await c.page.reload(force=True)
    await c.at_menu()
    for whose in ('', 'promax-'):
        await c.page.pick('install', c.package('install', f'{whose}janus'))
        await needs_its_own(c)
        for package in (('install', f'{whose}janus'), ('self-update', f'{whose}jbm')):
            await c.page.pick('self-update', c.package(*package))
            await fails(c, 'self-update', 'wrong-watch')
    c.unchanged(before, 'the packages were refused')
    await c.page.reload(force=False)
    await c.at_menu()
    ended = await c.press('restore')
    expect(ended is None, f'the restore failed: {ended}')
    await vendor(c)
    await c.off()
    c.given_back(before, jbm)
    c.vendor_updates()
    c.dark = False
    await c.pick()
    c.watch.on()
    f = await c.at_menu()
    expect(f['model'] == c.model.key and not f['bad'], f'not its JBM: {f["model"]}, {f["bad"]}')
    await c.user(*FLOWS['first'][2])
    await end(c, 'first')


async def needs_its_own(c):
    """
    JBM refuses an install with that sentence. The page that is out and the next one have two names
    for it: one that does not know the sentence gives it as the watch's own, watch-said, and one
    that does as jbm-foreign. Either is right only with the sentence, which both hand on.
    """
    why = await fails(c, 'install', 'watch-said', 'jbm-foreign')
    expect(why.get('text') == NEEDS_ITS_OWN, f'the install is refused for something else: {why}')


async def case_refuse_damaged(c):
    """
    Damaged packages: with one bit of the control packet turned nothing is written; with one of a
    program's, what is there stays the one that starts, and a good package is taken after.
    """
    await at_jbm(c, True)
    good = {'install': c.package('install', 'janus-next'),
            'self-update': c.package('self-update', 'jbm-next')}
    before = c.chip.state()
    for action, path in good.items():
        await c.page.pick(action, path, damage={'image': None})
        await fails(c, action, 'package-refused')
    c.unchanged(before, 'the packages were refused', but=ASKED)
    # The watch says it in its answer to the packet and on its screen: the page goes by the first
    for action, image in (('install', 0), ('self-update', 9)):
        await c.page.pick(action, good[action], damage={'image': image, 'packet': 5})
        await fails(c, action, 'came-broken', 'packet-refused')
    # Off and on: the JanusOS there starts again
    await c.off()
    c.watch.on()
    await c.confirmed()
    await c.off()
    c.installed('janus')
    c.watch.on()
    await c.pick('janus-next')
    await c.user('install', 'janus-next')
    await end(c, 'update')


async def fails(c, action, *reasons):
    """The action begins and ends by one of the reasons: what the page has of it."""
    ended = await c.press(action)
    expect(ended and ended['failed'] and ended['why']['reason'] in reasons,
           f'{action} did not fail by {" or ".join(reasons)}: {ended}')
    await c.at_menu()
    return ended['why']


# ---- both pages

async def same(c, flow):
    """
    The page of tools/webota/ sends the real programs what the library does, byte for byte before
    it is sealed. Until then, each connection's beginning, they are the same messages.
    """
    sent = {}
    for which in ('new', 'original'):
        await begin(c, flow, which)
        await c.user(*FLOWS[flow][2])
        await end(c, flow)
        sent[which] = [m if m.sealed else m[:3] for m in c.page.messages.sent]
        await c.page.close()
        c.page = None
    new, original = sent['new'], sent['original']
    c.log(f'{len(new)} messages of the library, {len(original)} of the page')
    for i, (a, b) in enumerate(zip(new, original)):
        expect(a == b, f'message {i + 1} is {a} from the library, {b} from the page')
    expect(len(new) == len(original), f'{len(new)} messages from the library, {len(original)} from '
                                      'the page')


CASES = {name[5:].replace('_', '-'): fn for name, fn in list(globals().items())
         if name.startswith('case_')}
KINDS = {'cut': cut, 'write': write, 'most': most, 'same': same}
# One of each kind, in a few minutes: for every change. An ULTRA3 is in two of them
QUICK = ['first-a', 'busy', 'hasty', 'vendor-back', 'vendor-torn', 'update-code', 'self',
         'repair-first', 'refuse-power-first', 'refuse-model', 'refuse-damaged',
         'ultra3-jbm-foreign', 'ultra3-refuse-foreign',
         'cut:code:lost:hcpu.260+', 'cut:code:stop:hcpu.100', 'cut:self:reload:jbm.150',
         'cut:self:power:jbm.200', 'write:first:backup:3', 'write:self:backup@next:2']
LONG = ['first-b', 'first-backup', 'takeover-cuts', 'takeover-cuts-b', 'update', 'self-mend',
        'repair-update', 'repair-back', 'repair-jbm', 'refuse-power', 'refuse-foreign',
        'same:first', 'same:update', 'same:code', 'same:self', 'ultra3-first-a', 'ultra3-first-b',
        'ultra3-jbm-foreign-b', 'ultra3-vendor-back', 'ultra3-takeover-cuts-b', 'ultra3-update',
        'ultra3-self']


def directory(name):
    return name.replace(':', '-')


def model_of(name):
    return ULTRA3 if name.startswith(ULTRA3.prefix) else PROMAX


async def run(setup, name):
    model = model_of(name)
    plain = name.removeprefix(model.prefix)
    kind, *how = plain.split(':')
    # One of the ULTRA3's alone has its whole name
    doing = KINDS.get(kind) or CASES.get(name) or CASES[plain]
    async with Case(setup, directory(name), model) as c:
        try:
            await doing(c, *how)
        except Exception as e:
            c.log(f'FAILED: {e}')
            raise


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--builds')
    p.add_argument('--webota')
    p.add_argument('--out')
    p.add_argument('--page', choices=('new', 'original'), default='new')
    p.add_argument('--seed', default='1')
    p.add_argument('--count', type=int, default=8)
    p.add_argument('--part', default='1/1')
    p.add_argument('-j', '--jobs', type=int, default=1)
    p.add_argument('--keep', action='store_true')
    # One case of many, whose end the one that has them all tells
    p.add_argument('--quiet', action='store_true', help=argparse.SUPPRESS)
    p.add_argument('--list', action='store_true')
    p.add_argument('-v', '--verbose', action='store_true')
    p.add_argument('cases', nargs='*', metavar='CASE')
    args = p.parse_args()
    if args.list and not args.builds:
        for name, fn in CASES.items():
            print(f'{name:22} {" ".join(fn.__doc__.split())}')
        return 0
    args.out = os.path.abspath(args.out)
    setup = Setup(args)
    names = []
    for name in args.cases:
        names += {'quick': QUICK,
                  'long': LONG + long_cases(setup, args.seed, args.count)}.get(name, [name])
    part, parts = map(int, args.part.split('/'))
    names = names[part - 1::parts]
    if args.list:
        print('\n'.join(names))
        return 0
    if args.jobs > 1:
        # Two runs of one name at a time would share its directory
        names = list(dict.fromkeys(names))
    if args.jobs > 1 and len(names) > 1:
        done = {}

        def one(name):
            done[name] = subprocess.run(
                [sys.executable, __file__, *map(str, alone(args)), name]).returncode == 0
        # What those of each watch begin with is made by one of them, first
        begin = [f'{model.prefix}first-a' for model in {model_of(name) for name in names}
                 if not os.path.exists(setup.taken_over(model))]
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            list(pool.map(one, begin))
            list(pool.map(one, [name for name in names if name not in done]))
        ok = [done[name] for name in names]
    else:
        ok = [go(setup, name) for name in names]
    failed = [name for name, good in zip(names, ok) if not good]
    if not args.quiet:
        print(f'e2e: {len(names) - len(failed)} of {len(names)} passed'
              f'{", not " + " ".join(failed) if failed else ""}', flush=True)
    return 1 if failed or not names else 0


def alone(args):
    """This script's options for one case."""
    given = ['--builds', args.builds, '--webota', args.webota, '--out', args.out, '--page',
             args.page, '--seed', args.seed]
    return given + ['--quiet'] + ['--keep'] * args.keep + ['-v'] * args.verbose


def go(setup, name):
    began = time.monotonic()
    try:
        asyncio.run(run(setup, name))
        print(f'e2e: {name} passed, {time.monotonic() - began:.0f} s', flush=True)
        return True
    except Exception as e:
        if not isinstance(e, (AssertionError, phone.Timeout)):
            traceback.print_exc()
        print(f'e2e: {name} FAILED: {e} ({os.path.join(setup.args.out, directory(name))})',
              flush=True)
        return False


if __name__ == '__main__':
    sys.exit(main())
