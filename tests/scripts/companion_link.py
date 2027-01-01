#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
"""
The link to a phone, end to end: JanusOS in QEMU with a Bluetooth controller over HCI, and the
phone of tools/companion/phone.py on the same air (docs/development/testing.md, "A phone for
QEMU"). What owns the companion's service in most of these only echoes
(tests/support/companion_echo.c): the protocol has tests of its own.

  companion_link.py SCENARIO --bridge BRIDGE --firmware ELF --dir DIR [--schemas FILE]

The firmware has the companion's service with the echo, but for some of them: page_alone,
page_peer, page_untrusted, page_phy, page_flood, page_deaf and page_gone are for a firmware with a radio
and no companion (page_asked is for both), no_owner for one with the service alone, and those whose names
begin with whole for JanusOS as it is, with the companion itself (companion_tests.cmake). These take --schemas,
the protocol's messages as protoc describes them.

Each scenario is a run of its own, on a new flash file. How long the watch takes for something is
measured by its own clock (Watch.when in phone.py): this computer may be busy with other things.
The console goes to DIR/companion_SCENARIO.log and is printed if the scenario fails. Ends with 77,
for CTest a test skipped, where this Python has no Bumble.
"""

import argparse
import asyncio
import contextlib
import json
import pathlib
import re
import struct
import subprocess
import sys
import time
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools' / 'companion'), str(ROOT / 'tools' / 'link')]

try:
    import phone
except SystemExit as missing:
    print(f'skipped: {missing}. Give the build a Python that has it: -DJANUS_BUMBLE_PYTHON=...')
    sys.exit(77)

import session as link_session  # noqa: E402
from bumble import att, core, hci  # noqa: E402
from google.protobuf import descriptor_pb2, descriptor_pool, message_factory  # noqa: E402

SKIPPED = 77
Phone = phone.Phone
IO = Phone.CAPABILITY
SCENARIOS = {}

# What the serial service answers whoever the watch's user has not allowed (dfu/dfu.h)
NOT_TRUSTED = b'\x80\0'
# The outcomes of commands (datacenter/include/datacenter/datacenter.h)
OK, ENODATA, ENOENT = 0, -2, -3
# The echo's orders (tests/support/companion_echo.c)
WAIT, BURST, BYE, FORGET = 0xf0, 0xf1, 0xf2, 0xf3
# Why a connection ended: the watch did it, or it was lost
ENDED_BY_WATCH = hci.HCI_ErrorCode.REMOTE_USER_TERMINATED_CONNECTION_ERROR
LOST = hci.HCI_ErrorCode.CONNECTION_TIMEOUT_ERROR
# And what the watch says as it ends one that nobody listens on
UNHEARD = 'nobody listens on the connection'
# What it says each time it has waited in vain for a client's radio, 3 s (link/link_bt.c)
DEAF = 'the client takes nothing'
# The chip's ID on this board (ports/mps2/device_id.c)
UID = b'janusmps'


async def within(awaitable, what):
    return await phone.within(phone.PATIENCE, awaitable, what)


def scenario(run):
    SCENARIOS[run.__name__] = run
    return run


def check(what, found, expected):
    if found != expected:
        raise AssertionError(f'{what}: {found!r}, not {expected!r}')
    print(f'  {what}: {found!r}')


class Rig:
    """One air, one watch at a time with its flash, and as many phones as a scenario wants."""

    def __init__(self, args, log):
        self.args = args
        self.log = log
        self.flash = pathlib.Path(args.dir) / f'companion_{args.scenario}.flash.bin'
        self.air = None
        self.watch = None

    async def start(self, companion=True):
        """The watch, or the watch again: what is in the flash stays."""
        if self.watch:
            await self.watch.stop()
        self.watch = phone.Watch(self.air, self.args.bridge, self.args.firmware, str(self.flash),
                                 self.log)
        await self.watch.start()
        if companion:
            await self.watch.send('dc watch phone/pairing')
            await self.watch.until('phone/pairing: state=0')
        return self.watch

    async def phone(self, n=0, **how):
        return await Phone(f'phone {n}', f'F0:F1:F2:F3:F4:{n:02X}', **how).start(self.air)

    async def pair(self, link, watch_yes=True, phone_yes=True):
        """The numbers compared, and an answer on each side. The numbers must be the same."""
        async def compare(number):
            check('the same number on both', await self.watch.pairing(phone.ASKING) == number, True)
            check('phone/pair_reply', await self.watch.answer(watch_yes), OK)
            return phone_yes
        await link.pair(compare)

    async def paired(self, n=0, **how):
        """A phone that is paired with and connected."""
        p = await self.phone(n, **how)
        link = await p.connect()
        await self.pair(link)
        await self.watch.pairing(phone.DONE)
        return p, link

    async def back(self, p, **how):
        """The same phone again, with its key and no question."""
        link = await p.connect(**how)
        await link.encrypt()
        await link.subscribe()
        return link


async def refused(what, attempt, error=None):
    """An attempt that has to fail: by an ATT error, a refused pairing or a key not taken."""
    try:
        await attempt
    except (core.ProtocolError, att.ATT_Error) as e:
        found = e.error_code
    else:
        raise AssertionError(f'{what} was not refused')
    if error is None:
        print(f'  {what}: refused ({found})')
    else:
        check(what, found, error)


async def echo(link, packet):
    await link.write(packet)
    check('an echo of %d bytes' % len(packet), await link.read() == packet, True)


def known(watch):
    """What the endpoint's owner was told of phones being known, since the start: the first is of
    the bonds as they were loaded."""
    told = [re.search(r'echo: known=(\d) link_known=(\d)', line or '') for line in watch.lines]
    return [(found[1], found[2]) for found in told if found]


NOBODY, SOMEBODY = ('0', '0'), ('1', '1')


async def nothing_asked(watch):
    """No number was on the watch since the last look: the line this waits for is a later one."""
    seen = watch.seen
    check('phone/pair_reply with nothing asked', await watch.answer(True), ENODATA)
    asked = [line for line in watch.lines[seen:] if 'phone/pairing: state=1' in (line or '')]
    check('numbers shown', asked, [])


# ---- the scenarios

@scenario
async def advertise(rig):
    """What the web page and a phone look for, and Info for anybody."""
    p = await rig.phone()
    found = await p.scan(phone.SERIAL)
    kind = core.AdvertisingData.Type
    check('the advertisement', bytes(found.advertisement),
          bytes([2, 1, 6, 17, 7]) + bytes(phone.SERIAL))
    check('the service in the scan response',
          found.response.get(kind.COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS), [phone.SERVICE])
    check('the name', found.response.get(kind.COMPLETE_LOCAL_NAME), 'JanusOS')
    check('the UUID before the name', [k for k, _ in found.response.ad_structures],
          [kind.COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS, kind.COMPLETE_LOCAL_NAME])
    check('bytes of the scan response, at most 31', len(bytes(found.response)) <= 31, True)
    link = await p.connect(found)
    check('Info without pairing', await link.info(), bytes([1, 0, 0, 0]))
    # The handles that JBM has as well: a browser may remember them (docs/architecture/companion.md)
    serial = await link.characteristic(phone.SERIAL, phone.SERIAL_DATA)
    check("the serial characteristic's handle", serial.handle, 14)


@scenario
async def refusals(rig):
    """Nothing without pairing, and no pairing but by numbers compared, with a bond."""
    denied = att.ErrorCode.INSUFFICIENT_AUTHENTICATION
    p = await rig.phone()
    link = await p.connect()
    await refused('Inbox', link.write(b'hello', response=True), denied)
    await refused('Outbox', link.subscribe(), denied)
    # Without a response there is nobody to refuse to: it is dropped
    await link.write(b'hello')
    await refused('Outbox, a second time', link.subscribe(), denied)
    await link.disconnect()
    for n, (what, how) in enumerate({
        'Just Works': {'capability': IO.NO_OUTPUT_NO_INPUT},
        'Just Works from a phone with a screen': {'capability': IO.DISPLAY_OUTPUT_ONLY},
        'a number to type in': {'capability': IO.KEYBOARD_INPUT_ONLY},
        'legacy pairing': {'sc': False},
        'pairing without a bond': {'bonding': False},
    }.items(), 1):
        q = await rig.phone(n, **how)
        link = await q.connect()
        await refused(what, link.pair())
        await refused(f'Outbox after {what}', link.subscribe(), denied)
        await link.disconnect()
    await nothing_asked(rig.watch)
    check('sessions', [line for line in rig.watch.lines if 'echo: opened' in line], [])


async def bond(rig, **how):
    p, link = await rig.paired(**how)
    check('Info of a watch that knows a phone', await link.info(), bytes([1, 0, 1, 0]))
    await link.subscribe()
    await echo(link, b'first')
    await link.disconnect()
    if how.get('private'):
        await p.new_address()
    link = await rig.back(p)
    await echo(link, b'again')
    # The watch restarts without a word, a while after the bond was made
    await asyncio.sleep(2.5)
    await rig.start()
    check('how the restart ends the connection', await link.over(), LOST)
    link = await rig.back(p)
    await echo(link, b'after a restart')
    await nothing_asked(rig.watch)


@scenario
async def pair(rig):
    """Paired once, known for good: over connections and a restart of the watch."""
    await bond(rig)


@scenario
async def pair_private(rig):
    """The same with a phone whose address changes, as phones' do."""
    await bond(rig, private=True)


@scenario
async def no_on_watch(rig):
    """The watch's user says no; then the phone asks again, and it is yes."""
    p = await rig.phone()
    link = await p.connect()
    await refused('pairing', rig.pair(link, watch_yes=False))
    await rig.watch.pairing(phone.FAILED)
    await refused('Outbox', link.subscribe(), att.ErrorCode.INSUFFICIENT_AUTHENTICATION)
    # While the watch says that it failed, there is no new question
    await refused('pairing again at once', link.pair())
    await rig.watch.pairing(phone.IDLE)
    shown = await rig.watch.when('pairing: state=0') - await rig.watch.when('pairing: state=4')
    check('failed is shown for 3 s', 2.5 < shown < 4, True)
    await nothing_asked(rig.watch)
    await rig.pair(link)
    await rig.watch.pairing(phone.DONE)
    await link.subscribe()
    await echo(link, b'yes after all')


@scenario
async def no_on_phone(rig):
    """The phone's user says no, before and after the watch's has said yes."""
    p = await rig.phone()
    link = await p.connect()

    async def no(_):
        await rig.watch.pairing(phone.ASKING)
        return False
    await refused('pairing', link.pair(no))
    await rig.watch.pairing(phone.FAILED)
    check('phone/pair_reply too late', await rig.watch.answer(True), ENODATA)
    await rig.watch.pairing(phone.IDLE)
    await refused('pairing', rig.pair(link, phone_yes=False))
    await rig.watch.pairing(phone.FAILED)
    check('the watch knows no phone', await link.info(), bytes([1, 0, 0, 0]))


@scenario
async def nobody_answers(rig):
    """The question on the watch ends by itself, and the phone is told."""
    p = await rig.phone()
    link = await p.connect()

    async def wait(_):
        await rig.watch.pairing(phone.ASKING)
        await asyncio.sleep(60)
    await refused('pairing', link.pair(wait))
    await rig.watch.pairing(phone.FAILED)
    took = await rig.watch.when('a pairing failed') - await rig.watch.when('wants to pair')
    check('given up after 28 to 31 s', 28 < took < 31, True)
    check('the phone is still connected', link.gone.is_set(), False)


@scenario
async def phone_never_answers(rig):
    """Yes on the watch, nothing on the phone: the watch ends it by the connection."""
    p = await rig.phone()
    link = await p.connect()

    async def wait(_):
        await rig.watch.pairing(phone.ASKING)
        # The state changes before the command is answered
        await rig.watch.send('dc call phone/pair_reply accept=1')
        await rig.watch.pairing(phone.WAITING)
        check('phone/pair_reply', await rig.watch.outcome('phone/pair_reply'), OK)
        check('phone/pair_reply a second time', await rig.watch.answer(False), ENODATA)
        await asyncio.sleep(60)
    with contextlib.suppress(ConnectionError):
        await link.pair(wait)
    check('the connection ends', await link.over(), ENDED_BY_WATCH)
    took = await rig.watch.when('a pairing given up') - await rig.watch.when('wants to pair')
    check('given up after 28 to 31 s', 28 < took < 31, True)
    await rig.watch.pairing(phone.FAILED)


@scenario
async def lost(rig):
    """The connection goes away: during a pairing, in a session, and in the middle of packets."""
    p = await rig.phone()
    link = await p.connect()

    async def gone(_):
        await rig.watch.pairing(phone.ASKING)
        rig.air.drop()
        await asyncio.sleep(60)
    with contextlib.suppress(ConnectionError):
        await link.pair(gone)
    await rig.watch.pairing(phone.FAILED)
    check('phone/pair_reply too late', await rig.watch.answer(True), ENODATA)
    await rig.watch.pairing(phone.IDLE)
    link = await p.connect()
    await rig.pair(link)
    await link.subscribe()
    await echo(link, b'here')
    rig.air.drop()
    await rig.watch.until('echo: closed peer=1')
    # Often: the watch's thread that sends is anywhere on its way through Zephyr's host by then
    for peer in range(2, 12):
        link = await rig.back(p)
        # Both ways at once, when it goes
        await link.write(struct.pack('<BHH', BURST, 5000, 244))
        for _ in range(20):
            await link.read()
        rig.air.drop()
        await rig.watch.until(f'echo: closed peer={peer}')
        await rig.watch.until(r'echo: sent 5000 of 244 bytes \(-\d+\)')
    link = await rig.back(p)
    await echo(link, b'and back')


@scenario
async def key_lost(rig):
    """The phone was reset: it pairs again, after a new comparison, in the place of its old bond."""
    p, link = await rig.paired()
    await link.disconnect()
    await rig.watch.pairing(phone.IDLE)
    await p.forget()
    link = await p.connect()
    await refused('Outbox', link.subscribe(), att.ErrorCode.INSUFFICIENT_ENCRYPTION)
    # A no leaves the watch the key it had: a stranger with the phone's address changes nothing
    await refused('pairing', rig.pair(link, watch_yes=False))
    check('the watch still knows the phone', (await link.info())[2], 1)
    await rig.watch.pairing(phone.IDLE)
    await rig.pair(link)
    await rig.watch.pairing(phone.DONE)
    await link.subscribe()
    await echo(link, b'paired again')
    check('what the owner was told', known(rig.watch), [NOBODY, SOMEBODY])
    await link.disconnect()
    await asyncio.sleep(2.5)
    await rig.start()
    link = await rig.back(p)
    await echo(link, b'with the new key')


@scenario
async def forget(rig):
    """Forget the phone: it is told, it is gone, and it is gone after a restart too."""
    p, link = await rig.paired()
    await link.subscribe()
    await asyncio.sleep(2.5)
    check('phone/forget', await rig.watch.call('phone/forget'), OK)
    check("the companion's last packet", await link.read(), b'\xff\x00')
    check('the connection ends', await link.over(), ENDED_BY_WATCH)
    link = await p.connect()
    check('Info of a watch that knows no phone', await link.info(), bytes([1, 0, 0, 0]))
    await refused("the phone's key", link.encrypt())
    await link.disconnect()
    check('phone/forget with nothing to forget', await rig.watch.call('phone/forget'), OK)
    check('what the owner was told', known(rig.watch), [NOBODY, SOMEBODY, NOBODY])
    await rig.start()
    link = await p.connect()
    check('Info after a restart', await link.info(), bytes([1, 0, 0, 0]))
    await refused("the phone's key after a restart", link.encrypt())


@scenario
async def forget_one(rig):
    """A phone has itself forgotten: it alone, for good, and even if it does not wait for it."""
    def order(back, ms=0):
        return struct.pack('<BHH', FORGET, back, ms)

    async def gone(p, others):
        link = await p.connect()
        check('Info', await link.info(), bytes([1, 0, others, 0]))
        await refused("the forgotten phone's key", link.encrypt())
        await link.disconnect()

    first, link = await rig.paired(0, private=True)
    await link.disconnect()
    await rig.watch.pairing(phone.IDLE)
    second, link = await rig.paired(1)
    await link.subscribe()
    await rig.watch.until('echo: opened peer=1')
    await link.disconnect()
    link = await rig.back(first)
    # A session before the last one, and one that never was
    for back in (1, 2):
        await echo(link, order(back))
        await rig.watch.until(f'echo: forget peer={2 - back}')
        await echo(link, b'still here')
    await link.write(order(0))
    check('the last words', await link.read(), order(0))
    check('the connection ends', await link.over(), ENDED_BY_WATCH)
    await gone(first, 1)
    link = await rig.back(second)
    await echo(link, b'the other one')
    check('what the owner was told', known(rig.watch), [NOBODY, SOMEBODY])
    check('nobody was told to leave', [x for x in rig.watch.lines if 'echo: leaving' in x], [])
    # Written at once, not after the 2 s that other settings wait; but not in no time
    await asyncio.sleep(1)
    await rig.start()
    await gone(first, 1)
    link = await rig.back(second)
    await link.write(order(0, 500))
    check('the last words', await link.read(), order(0, 500))
    await link.disconnect()
    await rig.watch.until('echo: closed peer=1')
    await rig.watch.until('link: a phone is forgotten, 0 known')
    await gone(second, 0)
    await asyncio.sleep(1)
    # Of the bonds as they were loaded, and of the last one's end
    check('what the owner was told', known(rig.watch), [SOMEBODY, NOBODY])
    await rig.start()
    await gone(second, 0)


@scenario
async def many(rig):
    """Four phones are remembered. A fifth takes the first one's place, once it is paired with."""
    phones = []
    for n in range(4):
        p, link = await rig.paired(n)
        await link.disconnect()
        await rig.watch.pairing(phone.IDLE)
        phones.append(p)
    # Asking alone takes nobody's place
    fifth = await rig.phone(4)
    link = await fifth.connect()
    await refused('pairing', rig.pair(link, watch_yes=False))
    await link.disconnect()
    await rig.watch.pairing(phone.IDLE)
    link = await rig.back(phones[0])
    await link.disconnect()
    link = await fifth.connect()
    await rig.pair(link)
    await rig.watch.pairing(phone.DONE)
    await link.disconnect()
    for p in phones[1:] + [fifth]:
        await (await rig.back(p)).disconnect()
    link = await phones[0].connect()
    await refused("the first phone's key", link.encrypt())
    await link.disconnect()
    # The order outlives a restart: the second is the oldest now
    await asyncio.sleep(2.5)
    await rig.start()
    p, link = await rig.paired(5)
    await link.disconnect()
    for p in phones[2:] + [fifth, p]:
        await (await rig.back(p)).disconnect()
    link = await phones[1].connect()
    await refused("the second phone's key", link.encrypt())


@scenario
async def mtu(rig):
    """The smallest MTU, one that grows during the session, and the largest."""
    p, link = await rig.paired()
    await link.disconnect()
    for asked, packet in ((None, 20), (23, 20), (185, 182), (247, 244), (517, 244)):
        link = await rig.back(p, mtu=asked)
        await rig.watch.until(f'echo: opened peer=[0-9]+ packet={packet}$')
        check(f'the longest packet, MTU {asked}', link.packet, packet)
        for n in (1, packet - 1, packet):
            await echo(link, bytes(range(n)))
        if asked is None:
            await link.peer.request_mtu(247)
            await rig.watch.until('echo: resized peer=[0-9]+ packet=244$')
            await echo(link, bytes(244))
        await link.disconnect()


@scenario
async def window(rig):
    """Packets both ways as fast as a window allows, none lost, none changed, all in order."""
    count, size, credit = 600, 244, 8
    p, link = await rig.paired()
    await link.subscribe()
    room = asyncio.Semaphore(credit)

    def packet(i, order):
        return struct.pack(order, i) + bytes([i & 0xff]) * (size - 2)

    async def send():
        for i in range(count):
            await room.acquire()
            # The high byte first: a packet of the echo's orders begins with F0 to F2
            await link.write(packet(i, '>H'))

    async def receive(order, after=lambda: None):
        for i in range(count):
            if (got := await link.read()) != packet(i, order):
                raise AssertionError(f'packet {i} is {got[:8].hex(" ")}... of {len(got)} bytes')
            after()
    began = time.monotonic()
    await asyncio.gather(send(), receive('>H', room.release))
    took = time.monotonic() - began
    print(f'  {count} packets of {size} bytes there and back in {took:.1f} s: '
          f'{2 * count * size / took / 1024:.0f} KB/s')
    # As many as the watch can send at once, with nobody holding it back
    await link.write(struct.pack('<BHH', BURST, count, size))
    await receive('<H')
    await rig.watch.until(rf'echo: sent {count} of {size} bytes \(0\)')
    print(f'  {count} packets in a burst')


@scenario
async def overrun(rig):
    """A phone that sends more than there is room for loses the connection, and nothing else."""
    p, link = await rig.paired()
    await link.subscribe()
    await link.write(struct.pack('<BH', WAIT, 2000))
    for i in range(40):
        await link.write(bytes([i]) * 20)
    check('the connection ends', await link.over(), ENDED_BY_WATCH)
    await rig.watch.until('echo: closed peer=1')
    link = await rig.back(p)
    await echo(link, b'one at a time')


@scenario
async def goodbye(rig):
    """The watch closes a session: what it sent before arrives, then the connection ends."""
    p, link = await rig.paired()
    await link.subscribe()
    await link.write(struct.pack('<BH', BYE, 40))
    for i in range(40):
        check(f'packet {i}', struct.unpack('<H', (await link.read())[:2])[0], i)
    check('the connection ends', await link.over(), ENDED_BY_WATCH)
    # And a session that the phone ends, the connection staying
    link = await rig.back(p)
    await rig.watch.until('echo: opened peer=2')
    await link.unsubscribe()
    await rig.watch.until('echo: closed peer=2')
    await refused('Inbox without a session', link.write(b'late', response=True),
                  att.ErrorCode.CCCD_IMPROPERLY_CONFIGURED)
    await link.subscribe()
    await rig.watch.until('echo: opened peer=3')
    await echo(link, b'another')


@scenario
async def unheard(rig):
    """A client that listens to nothing is let go after 20 s, a phone that is pairing is not."""
    p = await rig.phone()
    link = await p.connect()
    await rig.watch.sleep(14)

    async def slow(_):
        await rig.watch.pairing(phone.ASKING)
        await rig.watch.sleep(14)
        check('phone/pair_reply', await rig.watch.answer(True), OK)
        return True
    await link.pair(slow)
    paired = await rig.watch.when('paired with a phone')
    check('connected after more than 20 s', paired - await rig.watch.when('link: connected') > 20
          and not link.gone.is_set(), True)
    check('the connection ends', await link.over(), ENDED_BY_WATCH)
    check('20 s after the pairing', 19 < await rig.watch.when(UNHEARD) - paired < 22, True)


@scenario
async def session(rig):
    """The phone's end of the protocol, for the tests of the companion: here it talks to itself."""
    # The echo is as good as a peer: a request comes back as one of the watch's, and so do credit
    # and the response to it
    kind, service = phone.jcp.Kind, phone.jcp.Service.CORE
    body = bytes(range(256)) * 15
    p, link = await rig.paired()
    await link.disconnect()
    for asked in (None, 247):
        link = await p.connect(mtu=asked)
        await link.encrypt()
        s = await phone.Session(link).open()
        # What Hello would agree on
        s.limits(8, 4096)
        answer = asyncio.ensure_future(s.request(service, 7, body))
        request = await within(s.requests.get(), 'the request')
        check(f'a request in packets of {link.packet} bytes', request.payload == body, True)
        await s.respond(request, body[::-1])
        check('its response', (await answer).payload == body[::-1], True)
        await s.send(phone.jcp.Message(kind.EVENT, 0, service, 9, 0, b'news'))
        event = await within(s.events.get(), 'the event')
        check('an event', (event.method, event.payload), (9, b'news'))
        await s.close()
        check('the end', str(await within(s.closed, 'the end')) != '', True)


async def stopping(watch, since):
    """How long the watch took to restart, from this line on."""
    return await watch.when('reboot: now') - await watch.when(since)


@scenario
async def restart(rig):
    """The watch restarts by itself: the phone hears why, is let go, and finds it again."""
    p, link = await rig.paired()
    await link.subscribe()
    # Into JBM's menu, which this board has no place to ask for: it stays, and so does the link
    check('system/reboot', await rig.watch.call('system/reboot', 'recovery=1'), ENOENT)
    await echo(link, b'still here')
    await rig.watch.send('dc call system/reboot recovery=0')
    check("the companion's last packet", await link.read(), b'\xff\x01')
    check('the connection ends', await link.over(), ENDED_BY_WATCH)
    await rig.watch.until('reboot: now')
    check('soon', await stopping(rig.watch, 'echo: leaving') < 0.9, True)
    await rig.watch.until('advertising as')
    # A companion that is too busy to say goodbye holds the watch up for a second
    link = await rig.back(p)
    await link.write(struct.pack('<BH', WAIT, 5000))
    await rig.watch.send('dc call system/reboot recovery=0')
    check('the connection ends', await link.over(), ENDED_BY_WATCH)
    await rig.watch.until('reboot: now')
    check('after a second', 0.9 < await stopping(rig.watch, 'echo: leaving') < 2, True)
    await rig.watch.until('advertising as')
    # Nobody there: nothing to wait for
    await rig.watch.send('dc watch phone/pairing')
    await rig.watch.until('phone/pairing: state=0')
    await rig.watch.send('dc call system/reboot recovery=0')
    await rig.watch.until('reboot: now')
    check('at once', await stopping(rig.watch, 'phone/pairing: state=0') < 0.9, True)
    check('late', [x for x in rig.watch.lines if 'the link has not ended' in x], [])
    await rig.watch.until('advertising as')
    await echo(await rig.back(p), b'and again')


class Page:
    """The web page's end of its serial service (tools/webota/src/protocol.js) and of its session
    (docs/architecture/link-session.md). key is that of a client the watch's user allowed before,
    or the one of tests/support/link_test.conf, which nobody has to allow."""

    DEVICE_INFO, REBOOT = 0x88, 0x8e
    TEST_KEY = bytes.fromhex(re.search(
        r'^CONFIG_JANUS_LINK_TEST_KEY="(\w+)"$',
        (ROOT / 'tests/support/link_test.conf').read_text(), re.MULTILINE)[1])

    def __init__(self, link, key=TEST_KEY):
        self.link = link
        self.client = link_session.Client(key)
        self.parts = asyncio.Queue()
        self.frames = link_session.Reassembler()

    async def open(self):
        await self.link.subscribe(phone.SERIAL, phone.SERIAL_DATA, self.parts.put_nowait)
        return self

    async def send(self, message, category=link_session.PLAIN):
        data = await self.link.characteristic(phone.SERIAL, phone.SERIAL_DATA)
        for frame in link_session.frames(message, min(self.link.packet, 244), category):
            await data.write_value(frame, with_response=False)

    async def next(self, category=link_session.PLAIN):
        """The next message of the watch, which has to be of this category."""
        while True:
            part = bytes(await within(self.parts.get(), 'the answer to the page'))
            if whole := self.frames.push(part):
                check('the kind of answer', whole[0], category)
                return whole[1]

    async def answer(self, message, expected):
        """The body of the plain answer, which is this message."""
        await self.send(message)
        ident, body = link_session.parse(await self.next())
        check('the answer to the page', ident, expected)
        return body

    async def plain(self, message, body=b''):
        """A message of a client that is not trusted, or has never heard of it."""
        return await self.answer(link_session.message(message, body), message + 1)

    async def resume(self):
        """In with the key, and no question."""
        self.client.resume_reply(await self.answer(self.client.resume(), link_session.RESUME_REPLY))
        return self

    async def ask(self):
        """The watch's user is asked: the number this side shows."""
        reply = await self.answer(self.client.pair(), link_session.PAIR_REPLY)
        return self.client.pair_number(
            await self.answer(self.client.pair_reply(reply), link_session.PAIR_NUMBER))

    async def allowed(self):
        """The user's answer. Raises link_session.Refused if it is no."""
        return self.client.session(await self.next(link_session.SEALED))

    async def request(self, message, body=b''):
        """A message of a trusted client, and its answer."""
        sealed = self.client.sender.seal(link_session.message(message, body))
        await self.send(sealed, link_session.SEALED)
        sealed = await self.next(link_session.SEALED)
        ident, answer = link_session.parse(self.client.receiver.open(sealed))
        check('the answer to the page', ident, message + 1)
        return answer


def is_janus(info):
    check("the program's version", info[28:60].split(b'\0')[0].startswith(b'JanusOS '), True)


@scenario
async def web_page(rig):
    """The web page on the same firmware: alone, beside a paired phone, and its restart."""
    p = await rig.phone()
    link = await p.connect(await p.scan(phone.SERIAL))
    page = await Page(link).open()
    is_janus(await page.plain(Page.DEVICE_INFO, b'\0'))
    await page.resume()
    is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
    await rig.pair(link)
    await link.subscribe()
    for _ in range(20):
        await asyncio.gather(link.write(b'x' * 100), page.request(Page.DEVICE_INFO, b'\0'))
        if await link.read() != b'x' * 100:
            raise AssertionError('the echo beside the page is another packet')
    await link.disconnect()
    # The host must not remember who listened: this time only the companion's service is used
    link = await rig.back(p)
    await echo(link, b'only me')
    page = await (await Page(link).open()).resume()
    await page.request(Page.REBOOT, b'\0')
    check("the companion's last packet", await link.read(), b'\xff\x01')
    check('the connection ends', await link.over(), ENDED_BY_WATCH)
    await rig.watch.until('advertising as')
    link = await rig.back(p)
    await echo(link, b'after the restart')


async def question(rig, page, answer):
    """The watch's question: the numbers compared, and the answer typed on its console."""
    number = await page.ask()
    shown = await rig.watch.until(r'TEST: allow the client with the number (\d{6})\?')
    check('the same six digits on both', shown[1] == number, True)
    await rig.watch.type(answer)


@scenario
async def page_asked(rig):
    """A page the watch has never seen: refused, then allowed, then known without a question."""
    p = await rig.phone()

    async def connect(key=None):
        return await Page(await p.connect(await p.scan(phone.SERIAL)), key).open()
    page = await connect()
    check('the flag of the session', (await page.plain(Page.DEVICE_INFO, b'\0'))[
        link_session.INFO_FLAGS] & link_session.INFO_SESSION, link_session.INFO_SESSION)
    check('a restart for anybody', await page.plain(Page.REBOOT, b'\0'), NOT_TRUSTED)
    # What is typed before the question is no answer to it. The bridge begins with what it is sent
    # once the first screen stands still, so it is there when the watch answers what comes after
    await rig.watch.type('yyyy')
    await rig.watch.send('echo typed')
    await rig.watch.until('^typed')
    await question(rig, page, 'x?n')
    try:
        await page.allowed()
    except link_session.Refused as no:
        check('the answer', str(no), 'SESSION: 11')
    else:
        raise AssertionError('allowed after a no')
    check('who is refused is let go', await page.link.over(), ENDED_BY_WATCH)
    took = await rig.watch.when('ending its connection') - await rig.watch.when('not allowed')
    check('after 2 s', 1.5 < took < 3, True)

    page = await connect()
    # The rest after a question: the watch says how long, and the page tries again then
    reply = await page.answer(page.client.pair(), link_session.PAIR_REPLY)
    if reply[:2] != b'\0\0':
        check('seconds to wait', 1 <= reply[4] <= 3, True)
        await rig.watch.sleep(reply[4])
    else:
        await rig.watch.sleep(3)
    await question(rig, page, 'y')
    check('the seconds the key is kept', await page.allowed(), 600)
    is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
    key, asked = page.client.key, len([x for x in rig.watch.lines if x and 'TEST: allow' in x])
    await page.link.disconnect()
    page = await (await connect(key)).resume()
    is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
    check('questions meanwhile',
          len([x for x in rig.watch.lines if x and 'TEST: allow' in x]) - asked, 0)
    # The watch keeps the key over a restart of its own, for the same page alone
    await page.request(Page.REBOOT, b'\0')
    check('the connection ends', await page.link.over(), ENDED_BY_WATCH)
    await rig.watch.until('the client from before the restart is known')
    await rig.watch.until('advertising as')
    page = await (await connect(key)).resume()
    is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
    check('questions meanwhile',
          len([x for x in rig.watch.lines if x and 'TEST: allow' in x]) - asked, 0)
    # Switched off, it forgets it
    await rig.start(companion=False)
    page = await connect(key)
    reply = await page.answer(page.client.resume(), link_session.RESUME_REPLY)
    check('the key after the watch was off', reply[:2], NOT_TRUSTED)


def peer(conf):
    """The client that a build with this file lets in by itself, and one that is nearly it."""
    address = re.search(r'^CONFIG_JANUS_LINK_TEST_PEER="([\w:]+)"$',
                        (ROOT / conf).read_text(), re.MULTILINE)[1]
    return address, f'{address[:-2]}{int(address[-2:], 16) ^ 1:02X}'


LET_IN = 'a client is let in by CONFIG_JANUS_LINK_TEST_PEER'


@scenario
async def page_peer(rig):
    """The one client that a build for tests lets in with nobody answering, by its public address.
    Another address is asked about, and so are the same bytes as a random one."""
    address, other = peer('tests/support/link_test.conf')
    mine = await rig.phone(public=address)
    strangers = {'another address': await rig.phone(1, public=other),
                 'its bytes, as a random address': await Phone('phone 2', address).start(rig.air)}

    async def connect(p):
        return await Page(await p.connect(await p.scan(phone.SERIAL)), None).open()

    def said(words):
        return len([x for x in rig.watch.lines if words in (x or '')])

    async def refuse():
        for what, p in strangers.items():
            print(f'  {what}')
            page = await connect(p)
            await question(rig, page, 'n')
            try:
                await page.allowed()
            except link_session.Refused as no:
                check('the answer', str(no), 'SESSION: 11')
            else:
                raise AssertionError('allowed after a no')
            check('who is refused is let go', await page.link.over(), ENDED_BY_WATCH)
            # The rest after a question
            await rig.watch.sleep(3)

    await refuse()
    check('let in by the option', said(LET_IN), 0)
    asked = said('TEST: allow')
    page = await connect(mine)
    await page.ask()
    check('the seconds the key is kept', await page.allowed(), 600)
    is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
    check('let in by the option', said(LET_IN), 1)
    check('questions on the console', said('TEST: allow') - asked, 0)
    await page.link.disconnect()
    await rig.watch.sleep(3)
    # That it was there is nothing to those who come after it
    await refuse()
    check('let in by the option', said(LET_IN), 1)
    check('the address on the console',
          [x for x in rig.watch.lines if address.lower() in (x or '').lower()], [])


@scenario
async def page_panel(rig):
    """The same question on the watch's screen, over the watch face: a finger answers it, and the
    screen is the watch's again however it ends."""
    p = await rig.phone()
    await rig.watch.until('wm: face: ')
    await rig.watch.send('dc watch phone/pairing')
    await rig.watch.until('phone/pairing: state=0')

    async def ask():
        page = await Page(await p.connect(await p.scan(phone.SERIAL)), None).open()
        number = await page.ask()
        shown, _ = await rig.watch.every(rf'phone/pairing: state={phone.ASKING} number=(\d+)',
                                         'wm: phone panel pairing$')
        check('the same number on both', int(shown[1]) == int(number), True)
        # The panel has moved in
        await asyncio.sleep(1)
        return page

    async def closed(state):
        """The panel gone, at once unless it says that it is done. The link's 3 s of rest after it."""
        gone = 'wm: phone panel pairing closed'
        if state == phone.DONE:
            await rig.watch.pairing(state)
            await rig.watch.until(gone)
        else:
            await rig.watch.every(gone, f'phone/pairing: state={state} ')
        await rig.watch.pairing(phone.IDLE)
        await asyncio.sleep(0.5)

    async def no(page, status):
        try:
            await page.allowed()
        except link_session.Refused as why:
            check('the answer', str(why), f'SESSION: {status}')
        else:
            raise AssertionError('allowed without a yes')

    page = await ask()
    await rig.watch.send('finger tap 205 378 80')
    await no(page, 11)
    await closed(phone.FAILED)

    page = await ask()
    await page.link.disconnect()
    await closed(phone.FAILED)

    page = await ask()
    await rig.watch.send('finger tap 205 296 80')
    check('the seconds the key is kept', await page.allowed(), 600)
    is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
    await closed(phone.DONE)
    await page.link.disconnect()

    page = await ask()
    await no(page, 0x81)
    await closed(phone.FAILED)
    asked, over = [await rig.watch.when(f'phone/pairing: state={state}')
                   for state in (phone.ASKING, phone.FAILED)]
    check('the seconds for an answer', 28 < over - asked < 31, True)
    check('a word about any of it', [x for x in rig.watch.lines if 'wm: notice' in (x or '')], [])


@scenario
async def page_untrusted(rig):
    """A page that listens and that nobody lets in: the watch takes one client at a time, and this
    one keeps the others out for 90 s and no longer."""
    p = await rig.phone()
    page = await Page(await p.connect(await p.scan(phone.SERIAL)), None).open()
    is_janus(await page.plain(Page.DEVICE_INFO, b'\0'))
    check('the connection ends', await page.link.over(120), ENDED_BY_WATCH)
    took = await rig.watch.when('ending its connection') - await rig.watch.when('link: connected')
    check('after 90 s', 89 < took < 95, True)


@scenario
async def page_phy(rig):
    """The 2M PHY, which a central with something else under way refuses. The watch asks again, 0.3,
    1 and 3 s after a no, and after 2 s without an answer. Then it leaves the connection alone."""
    p = await rig.phone()
    radio = rig.air.boards[0].radio

    async def connect(*answers):
        radio.phy, radio.phy_asked = answers, 0
        link = await p.connect(await p.scan(phone.SERIAL))
        await rig.watch.until('link: connected')
        return link

    async def told(line, seconds, asked):
        await rig.watch.until(f'link: {line}$')
        took = await rig.watch.when(f'link: {line}$') - await rig.watch.when('link: connected')
        check(f'"{line}" after {seconds} s', seconds <= round(took, 3) < seconds + 1.5, True)
        check('times it was asked for', radio.phy_asked, asked)

    link = await connect(False, hci.HCI_ErrorCode.COMMAND_DISALLOWED_ERROR, True)
    await told('2M PHY, asked 3 times', 1.3, 3)
    await link.disconnect()

    link = await connect(False)
    await told('1M PHY, asked 4 times', 4.3, 4)
    await asyncio.sleep(4)
    check('times it was asked for, 4 s later', radio.phy_asked, 4)
    await link.disconnect()

    link = await connect(None)
    await told('1M PHY, asked 4 times', 12.3, 4)
    await link.disconnect()

    # Gone between two of them. The next connection has all four again
    link = await connect(False)
    while radio.phy_asked < 2:
        await asyncio.sleep(0.05)
    await link.disconnect()
    await asyncio.sleep(1.5)
    check('times it was asked for, and not without a connection', radio.phy_asked, 2)
    link = await connect(False, False, False, True)
    await told('2M PHY, asked 4 times', 4.3, 4)
    await link.disconnect()

    # A central that says it has none, which the watch may have heard before it asks at all
    p.radio.le_features &= ~hci.LeFeatureMask.LE_2M_PHY
    await connect(False)
    line = 'link: 1M PHY, the central has no 2M$'
    await rig.watch.until(line)
    took = await rig.watch.when(line) - await rig.watch.when('link: connected')
    check('no 2M, known within 1.8 s', took < 1.8, True)
    check('asked for it once at most', radio.phy_asked <= 1, True)


@scenario
async def page_flood(rig):
    """A stranger who writes as fast as the air carries it, and asks to be let in meanwhile: what
    is too much is lost, and the watch is as good as before."""
    p = await rig.phone()
    # The wire's interrupts leave QEMU no time for the threads that end with the start
    await rig.watch.until('wm: face: ')
    await asyncio.sleep(1)
    page = await Page(await p.connect(await p.scan(phone.SERIAL)), None).open()
    data = await page.link.characteristic(phone.SERIAL, phone.SERIAL_DATA)
    junk, = link_session.frames(link_session.message(Page.REBOOT, bytes(236)), 244)
    sent, taken, began, ask = 0, 0, time.monotonic(), 0
    while (now := time.monotonic()) < began + 10:
        if now >= ask:
            await page.send(page.client.pair())
            ask = now + 0.5
        for _ in range(16):
            await data.write_value(junk, with_response=False)
        sent += 16
        # A radio holds back what the watch has no room for, and the wire here does not: with the
        # answer to a request, whatever it is, all before it has been taken
        with contextlib.suppress(att.ATT_Error):
            await within(data.read_value(), 'the answer to a request')
        # The most the air carries
        await asyncio.sleep(max(0, began + sent / 700 - time.monotonic()))
        while not page.parts.empty():
            if whole := page.frames.push(bytes(page.parts.get_nowait())):
                ident, body = link_session.parse(whole[1])
                taken += ident == link_session.PAIR_REPLY and body[:2] == bytes(2)
    print(f'{sent} writes, {taken} times PAIR')
    check('PAIR was taken in the middle of it', taken > 0, True)
    await page.link.disconnect()
    page = await (await Page(await p.connect(await p.scan(phone.SERIAL))).open()).resume()
    is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
    check('starts', len([x for x in rig.watch.lines if x and 'Booting Zephyr' in x]), 1)


@scenario
async def page_deaf(rig):
    """A stranger whose radio acknowledges nothing: the watch ends the connection and goes on."""
    p = await rig.phone()
    page = await Page(await p.connect(await p.scan(phone.SERIAL)), None).open()
    rig.air.boards[0].radio.unheard = True
    for _ in range(10):
        await page.send(link_session.message(Page.DEVICE_INFO, b'\0'))
    # page_gone counts these words, so they have to be the watch's
    await rig.watch.until(DEAF)
    check('the connection ends', await page.link.over(), ENDED_BY_WATCH)
    rig.air.boards[0].radio.unheard = False
    page = await (await Page(await p.connect(await p.scan(phone.SERIAL))).open()).resume()
    is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
    check('starts', len([x for x in rig.watch.lines if x and 'Booting Zephyr' in x]), 1)


@scenario
async def page_gone(rig):
    """The connection goes while the watch answers a page or waits for its radio: nothing of that
    is the next one's, and the watch waits no longer for the one that is gone."""
    p = await rig.phone()
    # As in page_flood: without the time for its end, the thread that boots is late for the watchdog
    await rig.watch.until('wm: face: ')
    for turn in range(20):
        page = await Page(await p.connect(await p.scan(phone.SERIAL)), None).open()
        rig.air.boards[0].radio.unheard = turn % 2 == 1
        for _ in range(12):
            await page.send(link_session.message(Page.DEVICE_INFO, b'\0'))
        # The watch is anywhere on its way through Zephyr's host by then
        await asyncio.sleep(turn * 0.004)
        rig.air.drop()
        rig.air.boards[0].radio.unheard = False
        page = await Page(await p.connect(await p.scan(phone.SERIAL))).open()
        await page.resume()
        # More than the host has room for at once
        for _ in range(8):
            is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
        check('and nothing else', page.parts.qsize(), 0)
        await page.link.disconnect()
        # A wait that outlives its connection has the link's thread for the rest of its 3 s: only
        # after them the watch advertises, and says that it waited. Look for these words and at no
        # clock. Once the next page is connected the time is over, and counted from the lost
        # connection by the watch's own clock it is 2.9 s, where a busy computer has taken 1.8 s
        # to the next one's trust without such a wait
        await rig.watch.until('link: disconnected')
        gone = rig.watch.seen
        await rig.watch.until('link: disconnected')
        check('waits for the one that was gone',
              [x for x in rig.watch.lines[gone:rig.watch.seen] if DEAF in x], [])
    check('starts', len([x for x in rig.watch.lines if x and 'Booting Zephyr' in x]), 1)


@scenario
async def one_question(rig):
    """A page and a phone's pairing on the same connection: the watch asks one thing at a time."""
    NOT_READY = b'\4\0'
    p = await rig.phone()
    link = await p.connect(await p.scan(phone.SERIAL))
    page = await Page(link, None).open()

    async def moves():
        info = await page.plain(Page.DEVICE_INFO, b'\0')
        return info[link_session.INFO_FLAGS] & link_session.INFO_MOVES
    check("JBM's own address without a phone", await moves(), 0)

    async def busy(least, most):
        """The page has to wait, and hears how long."""
        reply = await page.answer(page.client.pair(), link_session.PAIR_REPLY)
        check('a question for the page', reply[:2], NOT_READY)
        seconds = int.from_bytes(reply[4:6], 'little')
        check('the seconds it is to wait', least <= seconds <= most, True)
        return seconds

    async def compare(number):
        check('the same number on both', await rig.watch.pairing(phone.ASKING) == number, True)
        await busy(25, 35)
        check('phone/pair_reply', await rig.watch.answer(False), OK)
        return True
    await refused('pairing', link.pair(compare))
    await rig.watch.pairing(phone.FAILED)
    await rig.watch.sleep(await busy(1, 3))
    number = await page.ask()
    # On the same topic and panel as a phone's, whose turn comes after it
    shown = await rig.watch.pairing(phone.ASKING)
    check('the same number on the screen', shown == int(number), True)
    shown = await rig.watch.until(r'TEST: allow the client with the number (\d{6})\?')
    check('the same six digits on both', shown[1] == number, True)
    await refused('pairing while the page asks', link.pair())
    await rig.watch.type('y')
    await page.allowed()
    await rig.watch.pairing(phone.DONE)
    await refused('pairing right after', link.pair())
    # The watch's 3 s of rest
    await rig.watch.sleep(3)
    await rig.pair(link)
    await rig.watch.pairing(phone.DONE)
    info = await page.request(Page.DEVICE_INFO, b'\0')
    check("JBM's own address beside a phone",
          info[link_session.INFO_FLAGS] & link_session.INFO_MOVES, link_session.INFO_MOVES)


@scenario
async def no_owner(rig):
    """A firmware whose companion has not started: pairing works, a session is refused."""
    p, link = await rig.paired()
    error = att.ErrorCode
    await refused('subscribing', link.subscribe(), error.PROCEDURE_ALREADY_IN_PROGRESS)
    await refused('a packet', link.write(b'anybody?', response=True),
                  error.CCCD_IMPROPERLY_CONFIGURED)


@scenario
async def page_alone(rig):
    """A firmware without the companion: the web page's service and its rules, and no other."""
    p = await rig.phone()
    found = await p.scan(phone.SERIAL)
    kind = core.AdvertisingData.Type
    check('the advertisement', bytes(found.advertisement),
          bytes([2, 1, 6, 17, 7]) + bytes(phone.SERIAL))
    check('the scan response', list(found.response.ad_structures),
          [(kind.COMPLETE_LOCAL_NAME, b'JanusOS')])
    check("the watch's own address", bytes(found.address)[::-1], addresses(UID)[0])
    link = await p.connect(found)
    serial = await link.characteristic(phone.SERIAL, phone.SERIAL_DATA)
    check("the serial characteristic's handle", serial.handle, 14)
    check('the companion', await link.peer.discover_service(phone.SERVICE), [])
    await refused('pairing', link.pair())
    page = await Page(link).open()
    is_janus(await page.plain(Page.DEVICE_INFO, b'\0'))
    check('a restart for anybody', await page.plain(Page.REBOOT, b'\0'), NOT_TRUSTED)
    await page.resume()
    is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
    await page.request(Page.REBOOT, b'\0')
    check('the connection ends', await link.over(), ENDED_BY_WATCH)
    await rig.watch.until('advertising as')
    found = await p.scan(phone.SERIAL)
    check('the same after a restart', bytes(found.address)[::-1], addresses(UID)[0])
    link = await p.connect(found)
    check('who listens to nothing is let go', await link.over(), ENDED_BY_WATCH)
    took = await rig.watch.when(UNHEARD) - await rig.watch.when('link: connected')
    check('after 20 s', 19 < took < 22, True)


@scenario
async def script(rig):
    """A script with --hci: input, waits and shots, by the host's clock, on a socket's path."""
    await rig.watch.stop()
    where = pathlib.Path(rig.args.dir) / f'companion_{rig.args.scenario}.sock'
    where.unlink(missing_ok=True)
    server = await asyncio.get_running_loop().create_unix_server(
        lambda: phone.Board(rig.air), str(where))
    shot = pathlib.Path(rig.args.dir) / 'companion_script.png'
    shot.unlink(missing_ok=True)
    lines = pathlib.Path(rig.args.dir) / 'companion_script.bridge'
    lines.write_text('x dc get phone/pairing\nwait 1500\ntap 120 120\n'
                     f'wait 500\nshot {shot}\nuntil 20000 link: connected\n'
                     'x dc call phone/forget\nuntil 5000 phone/forget: status=0\n')
    process = await asyncio.create_subprocess_exec(
        rig.args.bridge, '--hci', str(where), '--flash', str(rig.flash), '--script', str(lines),
        rig.args.firmware, stdout=rig.log, stderr=subprocess.STDOUT)
    try:
        p = await rig.phone()
        found = await p.scan()
        for _ in range(100):
            if shot.exists():
                break
            await asyncio.sleep(0.1)
        check('a shot', shot.exists(), True)
        await p.connect(found)
        check('the script ends well', await within(process.wait(), 'its end'), 0)
    finally:
        if process.returncode is None:
            process.kill()
        server.close()
        where.unlink(missing_ok=True)


class Companion:
    """An app's end of the protocol (docs/architecture/companion-protocol.md) with the real one."""

    Service, Status, Reason = phone.jcp.Service, phone.jcp.Status, phone.jcp.Reason

    def __init__(self, rig, link):
        self.rig, self.link = rig, link
        files = descriptor_pb2.FileDescriptorSet.FromString(
            pathlib.Path(rig.args.schemas).read_bytes())
        self.pool = descriptor_pool.DescriptorPool()
        for file in files.file:
            self.pool.Add(file)
        self.session, self.heard = None, []

    def message(self, name):
        return message_factory.GetMessageClass(
            self.pool.FindMessageTypeByName(f'janus.companion.v1.{name}'))

    async def ask(self, service, method, request=None, answer=None,
                  status=phone.jcp.Status.OK):
        """The answer as a message, or None if it has none."""
        got = await self.session.request(service, method,
                                         request.SerializeToString() if request else b'')
        if got.status != status:
            raise AssertionError(f'{service.name}.{method}: {got.status!r}, not {status!r}')
        return self.message(answer).FromString(got.payload) if answer else None

    async def open(self, *services):
        """The session, greeted by a phone that can be asked to ring, and for these services."""
        self.session = await phone.Session(self.link).open()
        hello = self.message('HelloRequest')(major=1, minor=0)
        hello.limits.max_message, hello.limits.window, hello.limits.max_requests = 4096, 8, 4
        hello.phone.platform, hello.phone.name = 1, 'Phone of the tests'
        hello.phone.app, hello.phone.app_version = 'Test', '1.0'
        for service in (self.Service.PHONE, *services):
            hello.services.add(id=service, version=1)
        self.hello = await self.ask(self.Service.CORE, 1, hello, 'HelloResponse')
        self.session.limits(self.hello.limits.window, self.hello.limits.max_message)
        await self.rig.watch.until('phone/link: state=3 platform=1 name=Phone of the')
        return self

    async def set_time(self, unix_s, zone='Europe/London', offset=0, status=phone.jcp.Status.OK):
        request = self.message('SetTimeRequest')(
            unix_ms=int(unix_s * 1000), zone=zone, utc_offset_min=offset)
        return await self.ask(self.Service.TIME, 1, request,
                              'SetTimeResponse' if status == phone.jcp.Status.OK else None, status)

    async def history(self):
        """All buckets, a page after the other, and the history's number."""
        found, start = {}, 0
        while True:
            request = self.message('ReadHistoryRequest')(limit=3)
            setattr(request, 'from', start)
            page = await self.ask(self.Service.ACTIVITY, 2, request, 'ReadHistoryResponse')
            found |= {bucket.start: bucket.steps for bucket in page.buckets}
            if not page.more:
                return found, page.history_id
            start = page.next

    async def event(self, service, answer, method=0x8001, seconds=phone.PATIENCE):
        """The next one of this kind. The others stay for who asks for them."""
        while True:
            for event in self.heard:
                if (event.service, event.method) == (service, method):
                    self.heard.remove(event)
                    return self.message(answer).FromString(event.payload)
            self.heard.append(await phone.within(seconds, self.session.events.get(), 'an event'))

    async def over(self):
        """Why the watch has closed the session."""
        end = await within(self.session.closed, 'the end of the session')
        await self.link.over()
        return end.reason


async def companion(rig, link, *services):
    await rig.watch.send('dc watch phone/link')
    await rig.watch.until('phone/link: state=')
    return await Companion(rig, link).open(*services)


@scenario
async def whole(rig):
    """An app's day with JanusOS as it is: time, steps, settings, and each looks for the other."""
    p, link = await rig.paired()
    app = await companion(rig, link)
    on = app.Service
    check('the version', (app.hello.major, app.hello.minor), (1, 0))
    check('the services', [s.id for s in app.hello.services],
          [on.DEVICE, on.TIME, on.ACTIVITY, on.SETTINGS, on.MEDIA, on.UPDATE])
    # Noon in London on 15 January 2027, so that no midnight comes in between
    noon = 1800014400
    answer = await app.set_time(noon, 'Antarctica/Troll', 120)
    check('it knows the zone', answer.zone_known, False)
    await rig.watch.send('dc get time/clock')
    await rig.watch.until('time/clock: .*utc_offset_min=120 ')
    answer = await app.set_time(noon)
    check('it knows the other zone', answer.zone_known, True)
    check('the clock is right, to 3 s', abs(answer.correction_ms) < 3000, True)
    # The sensor has some at its start, and 500 after a start of its own
    await rig.watch.send('dc watch health/steps')
    steps = int((await rig.watch.until(r'health/steps: steps=(\d+) '))[1]) + 500
    await rig.watch.send('health 72 500')
    await rig.watch.until(f'health/steps: steps={steps} ')
    today = await app.ask(on.ACTIVITY, 1, None, 'Today')
    check('the steps of today', today.steps, steps)
    check('its day', today.day, 20270115)
    buckets, number = await app.history()
    check('the steps of the history', sum(buckets.values()), steps)
    # A setting from here, and one from there
    subscribe = app.message('SubscribeRequest')()
    subscribe.subscriptions.add(service=on.SETTINGS)
    subscribe.subscriptions.add(service=on.DEVICE, min_interval_ms=900000)
    await app.ask(on.CORE, 2, subscribe, 'SubscribeResponse')
    change = app.message('Settings')()
    change.display.brightness, change.goals.steps = 35, 9000
    now = await app.ask(on.SETTINGS, 2, change, 'Settings')
    check('changed', (now.display.brightness, now.goals.steps), (35, 9000))
    await rig.watch.send('dc get settings/display')
    await rig.watch.until('settings/display: brightness=35 ')
    await rig.watch.send('dc call settings/display_set brightness=50')
    while (await app.event(on.SETTINGS, 'Settings')).display.brightness != 50:
        pass
    print('  the event of a change on the watch')
    battery = await app.ask(on.DEVICE, 1, None, 'Battery')
    check('the battery', 0 < battery.percent <= 100, True)
    # The phone looks for the watch
    await rig.watch.send('dc watch phone/locate')
    await rig.watch.until('phone/locate: on=0')
    check('no search yet', (await app.event(on.DEVICE, 'Locating', 0x8002)).remaining_s, 0)
    await app.ask(on.DEVICE, 2, app.message('LocateRequest')(duration_s=20))
    await rig.watch.until('phone/locate: on=1')
    check('it says so', (await app.event(on.DEVICE, 'Locating', 0x8002)).remaining_s, 20)
    # The state changes before the command is answered
    await rig.watch.send('dc call phone/locate_stop')
    await rig.watch.until('phone/locate: on=0')
    check('phone/locate_stop', await rig.watch.outcome('phone/locate_stop'), OK)
    check('the phone hears of it', (await app.event(on.DEVICE, 'Locating', 0x8002)).remaining_s, 0)
    # And the watch for the phone
    await rig.watch.send('dc call phone/find seconds=30')
    request = await within(app.session.requests.get(), 'the request to ring')
    check('it is to ring', (request.service, request.method,
                            app.message('RingRequest').FromString(request.payload).duration_s),
          (on.PHONE, 1, 30))
    await app.session.respond(request)
    check('phone/find', await rig.watch.outcome('phone/find'), OK)
    # The app goes, the phone stays known
    await app.session.close()
    await rig.watch.until('phone/link: state=2')
    link = await rig.back(p)
    app = await Companion(rig, link).open()
    check('the history is the same', await app.history(), (buckets, number))
    await rig.watch.send('dc call system/reboot recovery=0')
    check('why the session ends', await app.over(), app.Reason.RESTART)
    await rig.watch.until('advertising as')
    app = await companion(rig, await rig.back(p))
    await app.set_time(noon + 60)
    # The sensor starts again as well, with steps of its own
    after, same = await app.history()
    check('the history after a restart', same, number)
    check('with all its steps', all(after.get(at, 0) >= n for at, n in buckets.items()), True)


@scenario
async def whole_console(rig):
    """What two threads of the watch say at once comes in whole lines."""
    watch, topic, rounds = rig.watch, 'health/steps', 500
    line = re.compile(rf'(\[\d+ ms\] )?{topic}:( \w+=\d+)+( \(dropped \d+\))?')
    await watch.send(f'dc watch {topic}')
    await watch.until(topic)
    first = len(watch.lines)
    # A thread below the gui's tells of each value, a moment after it is set: the gui thread is
    # asked for it sooner and later, so that its answer comes at any place of the other's line
    for n in range(rounds):
        await watch.send(f'dc set {topic} steps={10000 + n}')
        await asyncio.sleep(n % 40 / 10000)
        await watch.send(f'dc get {topic}')
        await watch.until(rf'(?<!\] ){topic}: steps=')
    told = [text for text in watch.lines[first:] if topic in text or 'goal=' in text]
    check('lines that are not whole', [text for text in told if not line.fullmatch(text)], [])
    check('answers', sum(not text.startswith('[') for text in told), rounds)
    check('lines of the other thread', any(text.startswith('[') for text in told), True)


@scenario
async def whole_music(rig):
    """What the phone plays: seen and controlled on the watch, with the cover while it looks."""
    async def ctl(action, value=0):
        await rig.watch.send(f'dc call phone/music_ctl action={action} value={value}')

    async def plays(app, tracks, covers):
        """A player that is served, until the scenario ends."""
        player = phone.Player(app.session, app.message, tracks, covers, piece=1500)
        tasks.append(asyncio.create_task(player.serve()))
        return player

    async def follow(player, on):
        await rig.watch.send(f'dc call phone/music_follow on={on}')
        check('phone/music_follow', await rig.watch.outcome('phone/music_follow'), OK)
        if player:
            check('the phone hears of it', (await within(player.follows.get(), 'Follow')).on,
                  bool(on))

    # The watch's actions (datacenter/include/datacenter/topics/phone.h)
    play, pause, following, previous, volume = range(5)
    tasks = []
    covers = {7: bytes(i * 7 & 0xff for i in range(20000)), 8: bytes(range(256)) * 128, 9: b'9' * 9}
    tracks = [{'title': 'Wind by the Sea', 'artist': 'Sam Lee', 'duration_ms': 238000, 'cover': 7,
               'volume': 40, 'line': 'And the tide'},
              {'title': 'Night Radio', 'artist': '', 'duration_ms': 0, 'cover': 8, 'volume': 40,
               'line': ''}]
    p, link = await rig.paired()
    await rig.watch.send('dc watch phone/music')
    await rig.watch.until('phone/music: state=0 ')
    await rig.watch.send('dc watch phone/cover')
    await rig.watch.until('phone/cover: id=0 ')
    await ctl(play)
    check('a command without a phone', await rig.watch.outcome('phone/music_ctl'), ENODATA)
    # Somebody looks already as the phone comes
    await follow(None, 1)
    try:
        app = await companion(rig, link, phone.jcp.Service.MEDIA)
        player = await plays(app, tracks, covers)
        wish = await within(player.follows.get(), 'Follow')
        check('it follows', (wish.on, wish.cover_edge, wish.cover_bytes), (True, 200, 32768))
        check('a track', await player.track(0), app.Status.OK)
        await rig.watch.until('phone/music: state=3 playing=1 can_next=1 can_prev=1 can_volume=1 '
                              'volume=40 .* title=Wind by the Sea artist=Sam Lee .*line=And the')
        await rig.watch.until('phone/cover: id=7 size=20000')
        check('each piece from where the one before ended',
              [offset for _, offset, _ in player.reads], list(range(0, 20000, 1500)))
        # A command passes a cover: this piece of it is not answered before the pause is
        player.gives.clear()
        await ctl(following)
        check('phone/music_ctl', await rig.watch.outcome('phone/music_ctl'), OK)
        await rig.watch.until('phone/music: .* title=Night Radio ')
        await ctl(pause)
        check('a pause while a cover comes', await rig.watch.outcome('phone/music_ctl'), OK)
        await rig.watch.until('phone/music: state=3 playing=0 .* title=Night Radio ')
        check('the cover waits', player.reads[-1][:2], (8, 0))
        player.gives.set()
        await rig.watch.until('phone/cover: id=8 size=32768')
        await ctl(volume, 55)
        check('the volume', await rig.watch.outcome('phone/music_ctl'), OK)
        await rig.watch.until('phone/music: .* volume=55 ')
        check('what the phone was asked for', [player.commands.get_nowait() for _ in range(3)],
              [(player.NEXT, 0), (player.PAUSE, 0), (player.VOLUME, 55)])
        # Nobody looks: no line, and no cover
        await player.set(line='The last bus')
        await rig.watch.until('phone/music: .*line=The last bus')
        # The line goes before the command is answered
        await rig.watch.send('dc call phone/music_follow on=0')
        await rig.watch.until('phone/music: .*line=$')
        check('phone/music_follow', await rig.watch.outcome('phone/music_follow'), OK)
        check('the phone hears of it', (await within(player.follows.get(), 'Follow')).on, False)
        read = len(player.reads)
        await player.set(cover=9, line='And nobody on it')
        await rig.watch.until('phone/music: .* cover=9 .*line=$')
        await follow(player, 1)
        await rig.watch.until('phone/cover: id=9 size=9')
        check('the cover once somebody looks', player.reads[read:], [(9, 0, player.reads[0][2])])
        # The phone goes, and what it plays with it
        await app.session.close()
        await rig.watch.until('phone/music: state=0 ')
        await rig.watch.until('phone/cover: id=0 ')
        app = await Companion(rig, await rig.back(p)).open(app.Service.MEDIA)
        player = await plays(app, tracks, covers)
        check('it still follows', (await within(player.follows.get(), 'Follow')).on, True)
        await player.set(status=1)
        await rig.watch.until('phone/music: state=1 ')
        await app.session.close()
        # A phone that cannot be asked
        app = await Companion(rig, await rig.back(p)).open()
        await ctl(play)
        check('a phone without media', await rig.watch.outcome('phone/music_ctl'), ENODATA)
    finally:
        for task in tasks:
            task.cancel()
        served = await asyncio.gather(*tasks, return_exceptions=True)
    check('the player has served to the end',
          [e for e in served if not isinstance(e, asyncio.CancelledError)], [])


async def open_general(watch, tap):
    """Settings' General page, from its root as it opens, whose last row it is."""
    await watch.send('crown 3')
    await watch.until('crown turn 3 12: launched taken')
    await asyncio.sleep(1)
    await tap(205, 428)


@scenario
async def whole_automatic(rig):
    """Who sets the clock: the switch from both sides, over a restart, and without a phone."""
    watch, denied = rig.watch, phone.jcp.Status.DENIED
    noon = 1800014400

    async def clock(what, zone, least):
        """The zone the watch has, and that its clock is at most 30 s past this."""
        await rig.watch.send('dc get settings/time')
        check(f'the zone {what}', (await rig.watch.until(r'settings/time: zone=(\S+) '))[1], zone)
        await rig.watch.send('dc get time/clock')
        now = int((await rig.watch.until(r'time/clock: epoch=(\d+) '))[1])
        check(f'the clock {what}', 0 <= now - least <= 30, True)

    async def tap(x, y, then=None):
        """By the board's own finger, which says a second later how it went and takes no other tap
        before that. What the tap does on the console comes first."""
        await rig.watch.send(f'finger tap {x} {y} 80')
        if then:
            await rig.watch.until(then)
        await rig.watch.until('finger: tap')

    async def switch(on):
        """The switch's row on Date & Time."""
        await tap(205, 126, f'settings/time: zone=.* automatic={on:d}$')

    async def heard(on):
        """The phone hears of it, and long before the interval it gave, a quarter of an hour."""
        news = await app.event(app.Service.SETTINGS, 'Settings')
        check('the event', news.time.automatic, on)

    p, link = await rig.paired()
    # Until then the panel that says so is over everything, and has the crown
    await watch.pairing(phone.IDLE)
    app = await companion(rig, link)
    await watch.send('dc watch settings/time')
    await watch.until('settings/time: zone=.* automatic=1$')
    subscribe = app.message('SubscribeRequest')()
    subscribe.subscriptions.add(service=app.Service.SETTINGS, min_interval_ms=900000)
    await app.ask(app.Service.CORE, 2, subscribe, 'SubscribeResponse')
    await heard(True)
    # A zone the watch has no table for, so by its offset
    await app.set_time(noon, 'Asia/Shanghai', 480)
    await clock('from the phone', 'UTC+08:00', noon)

    # Off from the phone, which then changes neither the clock nor the zone
    change = app.message('Settings')()
    change.time.automatic = False
    now = await app.ask(app.Service.SETTINGS, 2, change, 'Settings')
    check('off, says the watch', now.time.automatic, False)
    await watch.until('settings/time: zone=.* automatic=0$')
    await heard(False)
    await app.set_time(noon + 3600, status=denied)
    await clock('after a refused one', 'UTC+08:00', noon)

    # On from the watch, on its page
    await watch.send('crown press')
    await watch.until('crown press: root taken')
    await asyncio.sleep(1)
    await tap(293, 247)
    await open_general(watch, tap)
    await tap(205, 220)
    await switch(True)
    await heard(True)
    await app.set_time(noon + 3600)
    await clock('from the phone again', 'Europe/London', noon + 3600)

    # Off there too; and on from the phone while the user is at a new time, whose page goes
    await switch(False)
    await heard(False)
    await app.set_time(noon + 7200, status=denied)
    await tap(205, 314)
    await watch.send('wm')
    await watch.until('pm: depth 3')
    change.time.automatic = True
    await app.ask(app.Service.SETTINGS, 2, change, 'Settings')
    await watch.until('pm: close S:system/preferences/time.xml')
    await app.set_time(noon + 7200)
    await clock('once it is on', 'Europe/London', noon + 7200)

    # Off is for good while there is a phone, over a restart too
    change.time.automatic = False
    await app.ask(app.Service.SETTINGS, 2, change, 'Settings')
    await watch.send('dc call system/reboot recovery=0')
    check('why the session ends', await app.over(), app.Reason.RESTART)
    await watch.until('advertising as')
    app = await companion(rig, await rig.back(p))
    await app.set_time(noon + 10800, status=denied)
    await watch.send('dc watch settings/time')
    await watch.until('settings/time: zone=.* automatic=0$')

    # Without a phone it is on, and stays so
    await watch.send('dc call phone/forget')
    await watch.until('settings/time: zone=.* automatic=1$')
    check('why the session ends', await app.over(), app.Reason.FORGOTTEN)
    check('off without a phone', await watch.call('settings/time_set', 'automatic=0'), OK)
    await asyncio.sleep(1)
    await watch.send('echo a second later')
    await watch.until('a second later')
    await watch.send('dc get settings/time')
    check('and on again', (await watch.until('settings/time: .* automatic=([01])$'))[1], '1')


@scenario
async def whole_language(rig):
    """The watch speaks the phone's language until its user chooses one, on either side, and the
    phone's again from when the user wants that. Without a phone: the default, or a chosen one."""
    watch, denied = rig.watch, phone.jcp.Status.DENIED
    # The page's rows. Without a phone the first one is not there, and Chinese is the second
    phones_row, second_row = 126, 220

    async def tap(x, y, then=None):
        """By the board's own finger, as in whole_automatic."""
        await rig.watch.send(f'finger tap {x} {y} 80')
        if then:
            await rig.watch.until(then)
        await rig.watch.until('finger: tap')

    async def open_page():
        """Settings' Language page from the face, which has yet to come after a restart."""
        taken = None
        while taken != 'root taken':
            if taken:
                await asyncio.sleep(0.5)
            await rig.watch.send('crown press')
            taken = (await rig.watch.until('crown press: (.*)$'))[1]
        await asyncio.sleep(1)
        await tap(293, 247)
        await open_general(watch, tap)
        await tap(205, 314)

    def locale(language, automatic):
        """A line of settings/locale: the language and whose it is."""
        return f'settings/locale: language={language} .* automatic={automatic:d}$'

    async def next_locale():
        """What the next line has, whatever it is."""
        line = await rig.watch.until('settings/locale: language=(.*) hour12=. automatic=(.)$')
        return line.groups()

    async def shown(title, mode, code=''):
        """The page's own words, and which row has the mark."""
        await asyncio.sleep(0.5)
        await rig.watch.send('dc get preferences/language')
        check('the mark', (await rig.watch.until(r'preferences/language: (.*)$'))[1],
              f'mode={mode} code={code}')
        await rig.watch.send('tree')
        await rig.watch.until(rf'lv_label \[54,30 .*{title}')
        print(f'  the page says {title}')

    async def says(app, language, automatic=None, status=phone.jcp.Status.OK, brightness=None):
        """The phone sets its own language, or with automatic what its user has chosen there."""
        change = app.message('Settings')()
        change.locale.language = language
        if automatic is not None:
            change.locale.automatic = automatic
        if brightness is not None:
            change.display.brightness = brightness
        now = await app.ask(app.Service.SETTINGS, 2, change,
                            'Settings' if status == phone.jcp.Status.OK else None, status)
        if now:
            check('the watch answers', now.locale.language, language)
        else:
            print(f'  {language}: {status!r}')

    async def reboot():
        """A setting is in the flash 2 s after its change, and not before."""
        await asyncio.sleep(3)
        await rig.watch.send('dc call system/reboot recovery=0')

    async def heard(language, automatic):
        news = await app.event(app.Service.SETTINGS, 'Settings')
        check('the event', (news.locale.language, news.locale.automatic), (language, automatic))

    async def settings():
        return (await app.ask(app.Service.SETTINGS, 1, None, 'GetSettingsResponse')).settings

    p, link = await rig.paired()
    # Until then the panel that says so is over everything, and has the crown
    await watch.pairing(phone.IDLE)
    app = await companion(rig, link)
    await watch.send('dc watch settings/locale')
    await watch.until(locale('en', True))
    subscribe = app.message('SubscribeRequest')()
    subscribe.subscriptions.add(service=app.Service.SETTINGS)
    await app.ask(app.Service.CORE, 2, subscribe, 'SubscribeResponse')
    await heard('en', True)

    # The phone is in Chinese, and so is the watch
    await says(app, 'zh')
    await watch.until(locale('zh', True))
    await heard('zh', True)
    await open_page()
    await shown('语言', 2)

    # English, chosen on the watch: the phone's own is refused, and what comes with it too
    await tap(205, second_row, locale('en', False))
    await heard('en', False)
    await shown('Language', 1, 'en')
    before = await settings()
    await says(app, 'zh', status=denied)
    await says(app, 'zh', status=denied, brightness=before.display.brightness - 1)
    check('nothing has changed', await settings() == before, True)

    # Back to the phone's, whose language comes when it says it again
    await tap(205, phones_row, locale('en', True))
    await heard('en', True)
    await says(app, 'zh')
    await watch.until(locale('zh', True))
    await heard('zh', True)
    await shown('语言', 2)

    # Chosen on the phone, for good while there is one: over a restart too
    await says(app, 'en', automatic=False)
    await watch.until(locale('en', False))
    await heard('en', False)
    await shown('Language', 1, 'en')
    await reboot()
    check('why the session ends', await app.over(), app.Reason.RESTART)
    await watch.until('advertising as')
    app = await companion(rig, await rig.back(p))
    await says(app, 'zh', status=denied)
    await watch.send('dc watch settings/locale')
    await watch.until(locale('en', False))

    # The phone's language goes with the phone, in one step
    await says(app, 'zh', automatic=True)
    await watch.until(locale('zh', True))
    await watch.send('dc call phone/forget')
    check('forgotten', await next_locale(), ('en', '1'))
    check('why the session ends', await app.over(), app.Reason.FORGOTTEN)

    # And what the user chooses without a phone stays, over a restart too
    await open_page()
    await shown('Language', 0, 'en')
    await tap(205, second_row, locale('zh', True))
    await shown('语言', 0, 'zh')
    await reboot()
    await watch.until('advertising as')
    await watch.send('dc watch phone/link')
    await watch.until('phone/link: state=1')
    await asyncio.sleep(1)
    await watch.send('dc get settings/locale')
    check('chosen without a phone', await next_locale(), ('zh', '1'))


@scenario
async def whole_features(rig):
    """What a phone can do goes by the services in its Hello, and Settings' Phone page by that: with
    the released apps, one that lists nothing and a computer, each gone again, and forgotten."""
    watch, on = rig.watch, Companion.Service
    vectors = json.loads((ROOT / 'companion' / 'vectors' / 'features.json').read_text())
    hellos = {hello['name']: phone.jcp.decode_message(bytes.fromhex(hello['hex']))
              for hello in vectors['hellos']}
    words = ('No Phone', 'Connected', 'Your phone is not nearby', 'Open Janus on your phone to pair',
             'Update Janus on your phone', 'Ring Phone', 'Unpair Phone')

    async def tap(x, y):
        """By the board's own finger, as in whole_automatic."""
        await watch.send(f'finger tap {x} {y} 80')
        await watch.until('finger: tap')

    async def features(ring, media, update=0):
        await watch.until(f'phone/features: ring={ring} media={media} update={update}$')

    async def says(picture, *expected):
        """Of those words the page has these, and no others."""
        await asyncio.sleep(1)
        await watch.send('tree')
        await watch.send('echo that is all')
        found = set()
        while label := (await watch.until('lv_label .*"(.*)"|^that is all$'))[1]:
            found.add(label)
        check('the page says', tuple(w for w in words if w in found), expected)
        await watch.shot(pathlib.Path(rig.args.dir) / f'companion_features_{picture}.png')

    p, link = await rig.paired()
    # Until then the panel that says so is over everything, and has the crown
    await watch.pairing(phone.IDLE)
    await watch.send('dc watch phone/features')
    await features(2, 2)
    await watch.send('crown press')
    await watch.until('crown press: root taken')
    await asyncio.sleep(1)
    await tap(293, 247)
    await tap(205, 126)
    for picture, name, ring, media, update, page in (
            ('released', 'the released app 0.0.2', 4, 4, 0, ('Connected', 'Ring Phone')),
            ('older', 'the released app 0.0.1', 4, 3, 1,
             ('Connected', 'Update Janus on your phone', 'Ring Phone')),
            ('nothing', 'a phone that lists nothing', 3, 3, 1,
             ('Connected', 'Update Janus on your phone')),
            ('computer', 'a computer that lists nothing', 5, 3, 1,
             ('Connected', 'Update Janus on your phone'))):
        print(f'  {name}')
        app = Companion(rig, link)
        app.session = await phone.Session(link).open()
        got = await app.session.request(on.CORE, 1, hellos[name].payload)
        check('its Hello', got.status, phone.jcp.Status.OK)
        await features(ring, media, update)
        await says(picture, *page, 'Unpair Phone')
        if ring == 4:
            # The line about the update moves the row down
            await tap(205, 290 if update else 242)
            request = await within(app.session.requests.get(), 'the request to ring')
            check('it is to ring', (request.service, request.method), (on.PHONE, 1))
            await app.session.respond(request)
        else:
            check('phone/find', await watch.call('phone/find', 'seconds=5'), ENODATA)
            check('a word of it to the phone', app.session.requests.empty(), True)
        await app.session.close()
        await features(2, 2)
        await says('away', 'Your phone is not nearby', 'Unpair Phone')
        link = await rig.back(p)
    await watch.send('dc call phone/forget')
    await features(1, 1)
    await says('none', 'No Phone', 'Open Janus on your phone to pair')


@scenario
async def whole_forget(rig):
    """Forgotten, as either user wants it, and what a stranger on the same air gets: nothing."""
    p, link = await rig.paired(0)
    app = await companion(rig, link)
    await app.ask(app.Service.CORE, 4)
    check('why the session ends', await app.over(), app.Reason.FORGOTTEN)
    await rig.watch.until('phone/link: state=1')
    link = await p.connect()
    check('Info of a watch that knows no phone', await link.info(), bytes([1, 0, 0, 0]))
    await refused("the phone's key", link.encrypt())
    await link.disconnect()
    await rig.watch.pairing(phone.IDLE)
    p, link = await rig.paired(1)
    app = await Companion(rig, link).open()
    await rig.watch.send('dc call phone/forget')
    check('why the session ends', await app.over(), app.Reason.FORGOTTEN)
    await rig.watch.until('phone/link: state=1')
    link = await p.connect()
    await refused("the phone's key", link.encrypt())


def addresses(uid):
    """The watch's address and its boot manager's, from the chip's ID as link-session.md has it."""
    low = zlib.crc32(uid)
    second = zlib.crc32(b'JBM', zlib.crc32(uid, low))
    return [bytes([high >> 8 & 0xff | 0xc0, high & 0xff]) + low.to_bytes(4, 'big')
            for low, high in ((n, zlib.crc32(uid, n)) for n in (low, second))]


@scenario
async def whole_update(rig):
    """An app's way to the serial service, which writes firmware: a paired phone gets a key, and no
    question is asked. Nobody else gets one, nor this phone once it is forgotten."""
    jcp, denied = phone.jcp, att.ErrorCode.INSUFFICIENT_AUTHENTICATION
    wire = jcp.Endpoint(100, 4, 1024)
    wire.out.queue(jcp.encode_message(jcp.Message(jcp.Kind.REQUEST, 0, jcp.Service.UPDATE, 1, 1,
                                                  b'')), 0)
    begin, = wire.out.packets()
    stranger = await (await rig.phone(1)).connect()
    await refused('a stranger who begins', stranger.write(begin, response=True), denied)
    await refused('and who listens', stranger.subscribe(), denied)
    await stranger.disconnect()

    p, link = await rig.paired()
    app = await companion(rig, link)
    on = app.Service
    check('the watch lists it', [s.version for s in app.hello.services if s.id == on.UPDATE], [1])
    old = await app.ask(on.UPDATE, 1, None, 'BeginUpdateResponse')
    new = await app.ask(on.UPDATE, 1, None, 'BeginUpdateResponse')
    check('two keys', (len(old.key), len(new.key), old.key == new.key), (32, 32, False))
    check('the seconds it is kept', new.valid_s, 600)
    here, boot = addresses(bytes.fromhex(app.hello.device.serial))
    check("the watch's own address", bytes(link.connection.peer_address)[::-1], here)
    check("the boot manager's", new.boot_address, boot)

    async def trusted(page, key):
        """Whether the watch knows this key. It can be tried again on the same connection."""
        page.client = link_session.Client(key)
        reply = await page.answer(page.client.resume(), link_session.RESUME_REPLY)
        if reply[:2] == NOT_TRUSTED:
            return False
        page.client.resume_reply(reply)
        is_janus(await page.request(Page.DEVICE_INFO, b'\0'))
        return True

    page = await Page(link).open()
    check('the one before is no longer good', await trusted(page, old.key), False)
    check('the new one is', await trusted(page, new.key), True)
    await page.request(Page.REBOOT, b'\0')
    check('why the session ends', await app.over(), app.Reason.RESTART)
    await rig.watch.until('the client from before the restart is known')
    await rig.watch.until('advertising as')

    # With the key alone, as in the boot manager, which has no bond; and with the bond
    link = await p.connect(await p.scan(phone.SERIAL))
    page = await Page(link).open()
    check('after the restart', await trusted(page, new.key), True)
    await link.encrypt()
    app = await companion(rig, link)
    check('questions', [line for line in rig.watch.lines if 'asks to be let in' in (line or '')], [])

    await app.ask(on.CORE, 4)
    check('why the session ends', await app.over(), app.Reason.FORGOTTEN)
    await rig.watch.until('a phone is forgotten')
    page = await Page(await p.connect()).open()
    check('the key of a phone that is forgotten', await trusted(page, new.key), False)


def trouble(line):
    """An error or a stuck thread, but for those that are part of a scenario."""
    # A phone that refused, packets for a connection that was just lost, and restart()'s own
    expected = ('bt_smp: pairing failed (peer reason', 'bt_att: Unable to find ATT channel',
                'bt_att: ATT channel not connected', 'reboot: no recovery menu')
    return line and ('<err>' in line or 'has not checked in' in line) \
        and not any(text in line for text in expected)


async def run(args, log):
    rig = Rig(args, log)
    rig.flash.unlink(missing_ok=True)
    rig.air = await phone.Air().open()
    try:
        await rig.start(companion=not args.scenario.startswith('page_'))
        await SCENARIOS[args.scenario](rig)
        check('errors on the console', [line for line in rig.watch.lines if trouble(line)], [])
    finally:
        await rig.watch.stop()
        await rig.air.close()
        rig.flash.unlink(missing_ok=True)


def main():
    p = argparse.ArgumentParser(description='A test of the link to a phone.')
    p.add_argument('scenario', choices=SCENARIOS)
    p.add_argument('--bridge', required=True)
    p.add_argument('--firmware', required=True)
    p.add_argument('--dir', required=True, help='for the flash file and the log')
    p.add_argument('--schemas', help="the protocol's messages, protoc's --descriptor_set_out")
    args = p.parse_args()
    log = pathlib.Path(args.dir) / f'companion_{args.scenario}.log'
    began = time.monotonic()
    print(f'{args.scenario}: {SCENARIOS[args.scenario].__doc__.strip()}')
    try:
        with open(log, 'w', encoding='utf-8', errors='replace') as f:
            asyncio.run(run(args, f))
    except BaseException:
        print(log.read_text(encoding='utf-8', errors='replace'))
        raise
    print(f'{args.scenario}: passed in {time.monotonic() - began:.1f} s')


if __name__ == '__main__':
    main()
