# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The browser of tests/e2e/: page.mjs in node, whose navigator.bluetooth is a phone of
# tools/companion/phone.py's here, joined by a socket pair.
#
#   Messages  what the page writes, put together into the DFU protocol's messages and counted: what
#             a test cuts a link at, and compares two pages by
#   Page      one page: its packages, its buttons, its facts (install.js), and the radio behind it
#
# The radio does what Chrome's does where the page can tell: a write without response is taken at
# once and waits its turn; a write longer than the link's MTU allows is refused; a connection waits
# until the watch is heard, and ends as undone if it is let go of meanwhile; the devices the user
# has picked stay picked; the notifications of a characteristic, once asked for, are taken for on
# until they are turned off, over a new connection too, though the watch has forgotten them.

import asyncio
import collections
import contextlib
import json
import os
import socket
import struct
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools',
                                'companion'))

import phone  # noqa: E402
from bumble import core, hci  # noqa: E402
from bumble.att import ATT_Error  # noqa: E402
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
JSON, WRITTEN, NOTIFIED = range(3)
# The first byte of a write or notification of a message sealed by the link's session
SEALED = 2
# Writes taken from the page and not on the air yet: past them the next one waits
QUEUE = 64
# How long a connect looks for a watch that is not there, and the chooser for one to pick
CONNECT_S, CHOOSE_S = 40, 20


class BluetoothError(Exception):
    """As the page gets it: a DOMException's name and message."""

    def __init__(self, name, message):
        super().__init__(message)
        self.name = name


# The DFU protocol's messages (dfu/dfu_internal.h): a page's; the watch's answers, -rsp; and those
# of a package's images, which have the image's name too: hcpu-start, hcpu, hcpu-end
NAMES = {7: 'start-rsp', 9: 'end-rsp', 11: 'packet-rsp', 12: 'done', 13: 'done-rsp', 21: 'init',
         22: 'init-rsp', 32: 'ctrl', 33: 'ctrl-rsp', 34: 'ctrl-end', 35: 'lost-check', 37: 'abort',
         0x80: 'backup-info', 0x82: 'backup-read', 0x86: 'backup-end', 0x88: 'info',
         0x89: 'info-rsp', 0x8a: 'view', 0x8b: 'view-rsp', 0x8c: 'answer', 0x8d: 'answer-rsp',
         0x8e: 'reboot', 0x8f: 'reboot-rsp', 0x95: 'shell', 0x99: 'pair', 0x9a: 'pair-rsp',
         0x9b: 'nonce', 0x9c: 'nonce-rsp', 0x9d: 'allowed-rsp', 0x9e: 'resume', 0x9f: 'resume-rsp'}
IMAGES = {0: 'hcpu', 3: 'res', 9: 'jbm', 11: 'sys'}
# Each with where its body has the image's number
OF_IMAGE = {6: ('-start', 9), 10: ('', 0), 8: ('-end', 0)}


def message_name(number, body):
    if number in OF_IMAGE:
        after, at = OF_IMAGE[number]
        return IMAGES.get(body[at], str(body[at])) + after
    return NAMES.get(number, hex(number))


# A message, by its body's length and CRC-32
Sent = collections.namedtuple('Sent', 'link sealed name length crc')


class Messages:
    """
    The DFU protocol's messages out of the page's writes, or of the watch's notifications: each with
    the link it went over, in `sent`. at(point, act) has act() called once a message has begun:
    point is a name (message_name()), with .N for the Nth of them, and a + for once all of it is
    there. `reached` has the points whose act was called. A sealed one
    (docs/architecture/link-session.md) is read with `key`, the connection's for this way.
    """

    def __init__(self):
        self.sent = []
        self.left, self.sealed, self.key = b'', False, None
        self.counts = {}
        self.now = None
        self.acts = {}
        self.reached = []

    def at(self, point, act):
        name, _, nth = point.rstrip('+').partition('.')
        self.acts[name, int(nth or 1), point.endswith('+')] = (point, act)

    def _due(self, whole):
        if found := self.acts.pop((*self.now, whole), None):
            self.reached.append(found[0])
            return found[1]
        return None

    def _message(self):
        """As much of it as there is, whether its seal is whole or not: AES-GCM is a stream."""
        if not self.sealed:
            return self.left
        number, sealed = self.left[:8], self.left[8:]
        at = bytes(4) + number + (2).to_bytes(4, 'big')
        return Cipher(algorithms.AES(self.key), modes.CTR(at)).decryptor().update(sealed)

    def take(self, link, fragment):
        """A write; the acts that are due."""
        flag, acts = fragment[1], []
        if flag in (0, 1):
            self.left, self.sealed = fragment[4:], fragment[0] == SEALED
            message = self._message()
            number, = struct.unpack_from('<H', message)
            name = message_name(number, message[4:])
            self.counts[name] = self.counts.get(name, 0) + 1
            self.now = name, self.counts[name]
            acts.append(self._due(False))
        else:
            self.left += fragment[2:]
        if flag in (0, 3):
            message = self._message()
            length, = struct.unpack_from('<H', message, 2)
            crc = zlib.crc32(message[4:4 + length])
            self.sent.append(Sent(link, self.sealed, self.now[0], length, crc))
            acts.append(self._due(True))
        return [a for a in acts if a]


class Page:
    """
    A page in a browser. `facts` is what it says of the watch (install.js), always up to date;
    press() a button, by the action's name there. which is 'new', janus-webota's library, or
    'original', tools/webota's page.
    """

    def __init__(self, air, webota, node='node', private=False, log=None):
        self.air = air
        self.command = [node, os.path.join(HERE, 'page.mjs'), '--webota', webota]
        self.log = log
        self.phone = phone.Phone('Browser', private=private)
        self.private = private
        self.messages, self.answers = Messages(), Messages()
        self.facts = {}
        self.changed = asyncio.Condition()
        self.process = self.reader = self.writer = self.task = None
        self.calls, self.last = {}, 0
        self.jobs = set()
        # What went wrong in one of them, which until() raises
        self.failed = None
        # The connection, its number and the characteristic; the devices picked; whether the
        # notifications are taken for on; and the connect under way
        self.link = self.char = self.name = None
        self.links = 0
        self.picked = {}
        self.listening = False
        self.connecting = None
        self.loaded, self.gone = None, False
        self.files = {}
        # The handles of the characteristic and its descriptor, by the watch's name: a phone keeps
        # them for an address, whichever program answers at it
        self.handles = {}

    def say(self, text):
        if self.log:
            self.log(f'page: {text}')

    async def start(self):
        await self.phone.start(self.air)
        mine, other = socket.socketpair()
        self.process = await asyncio.create_subprocess_exec(
            *self.command, stdin=asyncio.subprocess.DEVNULL, stdout=sys.stderr,
            # As descriptor 3
            preexec_fn=lambda: os.dup2(other.fileno(), 3), pass_fds=(3, other.fileno()))
        other.close()
        self.reader, self.writer = await asyncio.open_connection(sock=mine)
        self.task = asyncio.create_task(self._read())
        await self.until(lambda f: self.loaded is not None, 30, 'the page to be there')
        return self

    async def close(self):
        if self.process and self.process.returncode is None:
            self.process.kill()
            await self.process.wait()
        if self.task:
            self.task.cancel()
        for job in list(self.jobs):
            job.cancel()
        await self._disconnect()

    # ---- the socket

    def _frame(self, kind, *parts):
        self.writer.write(struct.pack('<IB', 1 + sum(map(len, parts)), kind) + b''.join(parts))

    def _json(self, what):
        self._frame(JSON, json.dumps(what).encode())

    async def call(self, op, seconds=120, **more):
        self.last += 1
        number, answer = self.last, asyncio.get_running_loop().create_future()
        self.calls[number] = answer
        self._json({'call': number, 'op': op, **more})
        return await phone.within(seconds, answer, f"the page's answer to {op}")

    async def _read(self):
        try:
            while True:
                size, = struct.unpack('<I', await self.reader.readexactly(4))
                frame = await self.reader.readexactly(size)
                if frame[0] == WRITTEN:
                    call, = struct.unpack_from('<I', frame, 1)
                    # In the order they come, each taken before the next
                    await self._answer(call, self._write(frame[5:]))
                    continue
                m = json.loads(frame[1:])
                if m.get('event') == 'facts':
                    async with self.changed:
                        self.facts = m['facts']
                        self.changed.notify_all()
                elif m.get('event') == 'key':
                    way = self.messages if m['use'] == 'encrypt' else self.answers
                    way.key = bytes.fromhex(m['key'])
                elif m.get('event') == 'ready':
                    async with self.changed:
                        self.loaded = False
                        self.changed.notify_all()
                elif 're' in m:
                    answer = self.calls.pop(m['re'])
                    if answer.done():
                        continue
                    if 'error' in m:
                        answer.set_exception(AssertionError(f'the page: {m["error"]["message"]}'))
                    else:
                        answer.set_result(m['value'])
                else:
                    more = {k: v for k, v in m.items() if k not in ('call', 'op')}
                    self.job(self._answer(m['call'], getattr(self, f'_op_{m["op"]}')(**more)))
        except (asyncio.IncompleteReadError, ConnectionError):
            async with self.changed:
                self.gone = True
                self.changed.notify_all()

    def job(self, doing):
        job = asyncio.create_task(doing)
        self.jobs.add(job)
        job.add_done_callback(self._ended)

    def _ended(self, job):
        self.jobs.discard(job)
        if not job.cancelled() and (e := job.exception()):
            self.say(f'FAILED: {e!r}')
            self.fail(e)

    def fail(self, e):
        """Whoever waits for the page, now or later, gets the exception."""
        self.failed = self.failed or e

        async def tell():
            async with self.changed:
                self.changed.notify_all()
        self.telling = asyncio.create_task(tell())

    async def _answer(self, call, doing):
        try:
            answer = {'value': await doing}
        except BluetoothError as e:
            answer = {'error': {'name': e.name, 'message': str(e)}}
        except (ATT_Error, core.BaseError, core.BaseBumbleError, phone.Timeout, LookupError) as e:
            self.say(f'GATT: {e!r}')
            answer = {'error': {'name': 'NetworkError', 'message': f'GATT Error: {e!r}'}}
        self._json({'re': call, **answer})

    # ---- the radio

    async def _op_requestDevice(self, options):
        services = [s for f in options['filters'] for s in f.get('services', [])]
        assert str(phone.SERIAL).lower() in services, f'a chooser for {services}'
        try:
            found = await self.phone.scan(phone.SERIAL, CHOOSE_S)
        except phone.Timeout:
            raise BluetoothError('NotFoundError',
                                 'User cancelled the requestDevice() chooser.') from None
        return self._heard(found)

    def _heard(self, found):
        kinds = (core.AdvertisingData.COMPLETE_LOCAL_NAME,
                 core.AdvertisingData.SHORTENED_LOCAL_NAME)
        name = next(n for data in (found.advertisement, found.response) for k in kinds
                    if (n := data.get(k)))
        address = str(found.address)
        self.picked[address] = name
        return {'id': address, 'name': name}

    async def _op_getDevices(self):
        return [{'id': a, 'name': n} for a, n in self.picked.items()]

    async def _op_connect(self, id):  # noqa: A002: the page's name for it
        if self.connecting:
            raise BluetoothError('InvalidStateError', 'a second connect while one is under way')
        self.connecting = asyncio.create_task(self._connect(id))
        try:
            return await self.connecting
        except asyncio.CancelledError:
            raise BluetoothError('NetworkError', 'Connection attempt aborted') from None
        finally:
            self.connecting = None

    async def _connect(self, address):
        try:
            found = await self.phone.scan(phone.SERIAL, CONNECT_S)
        except phone.Timeout:
            raise BluetoothError('NetworkError',
                                 'Bluetooth Device is no longer in range.') from None
        if str(found.address) != address:
            raise BluetoothError('NetworkError', 'Bluetooth Device is no longer in range.')
        name = self._heard(found)['name']
        if self.private:
            await self.phone.new_address()
        connecting = asyncio.ensure_future(self.phone.connect(found))
        try:
            link = await asyncio.shield(connecting)
        except asyncio.CancelledError:
            # A watch that has restarted since it was heard may never come; one that has not is
            # connected to by now, or in a moment, and that link is nobody's
            await self.phone.device.cancel_connection()
            with contextlib.suppress(core.BaseBumbleError, hci.HCI_Error, phone.Timeout):
                await (await connecting).disconnect()
            raise
        self.links += 1
        self.link, self.char, self.name = link, None, name
        number = self.links
        self.say(f'link {number} to {name}, MTU {link.mtu}')
        # When both ends know that it is over, whoever ended it
        link.connection.on('disconnection', lambda reason: self._over(number, reason))
        return {'link': number, 'name': name}

    def _over(self, number, reason):
        self.say(f'link {number} over, {hci.HCI_ErrorCode(reason).name}')
        if self.links == number:
            self.link = self.char = None
        if self.writer and not self.writer.is_closing():
            self._json({'event': 'disconnected', 'link': number})

    def lose(self, both=True):
        """Out of range, at this end at least."""
        self.phone.radio.lose(both=both)

    async def _disconnect(self):
        if self.connecting:
            self.connecting.cancel()
        elif self.link:
            with contextlib.suppress(core.BaseBumbleError, hci.HCI_Error, phone.Timeout):
                # One whose other end is gone already does not answer
                await phone.within(5, self.link.disconnect(), 'the end of the link')

    async def _op_disconnect(self):
        await self._disconnect()

    async def _op_getPrimaryService(self, uuid):
        assert uuid == str(phone.SERIAL).lower(), uuid
        self._connected()

    def _connected(self):
        if not self.link:
            raise BluetoothError('NetworkError', 'GATT Server is disconnected. Cannot perform GATT '
                                                 'operations.')
        return self.link

    async def _op_getCharacteristic(self, uuid):
        assert uuid == str(phone.SERIAL_DATA).lower(), uuid
        link = self._connected()
        self.char = await link.characteristic(phone.SERIAL, phone.SERIAL_DATA)

    async def _op_stopNotifications(self):
        self._connected()
        if self.listening:
            await self.char.unsubscribe(force=True)
            self.listening = False

    async def _op_startNotifications(self):
        self._connected()
        if self.listening:
            return
        number, char = self.links, self.char

        def notified(value):
            self._act(self.answers.take(number, bytes(value)))
            # Lost with the link, if that was it
            if self.link:
                self._frame(NOTIFIED, struct.pack('<I', number), value)
        await char.subscribe(notified)
        self.listening = True
        self.handles[self.name] = (char.handle, *(d.handle for d in char.descriptors))

    def _act(self, acts):
        for act in acts:
            # Not waited for: it may need the page, which waits for this write
            if doing := act():
                self.job(doing)

    async def _write(self, data):
        link = self._connected()
        if len(data) > link.mtu - 3:
            raise BluetoothError('InvalidModificationError', f'{len(data)} bytes for {link.mtu}')
        await self.char.write_value(data, with_response=False)
        self._act(self.messages.take(self.links, data))
        queue = self.phone.device.host.le_acl_packet_queue
        while queue.pending > QUEUE and self.link is link:
            await asyncio.sleep(0.001)

    async def sent(self, seconds=30):
        """All the page has written is with the watch."""
        async def empty():
            queue = self.phone.device.host.le_acl_packet_queue
            while queue.pending:
                await asyncio.sleep(0.001)
        await phone.within(seconds, empty(), 'the writes to be out')

    # ---- who sits at the page

    async def load(self, which='new', **more):
        """More as page.mjs's load has it."""
        await self.call('load', which=which, **{'model': 'hk10promax', **more})
        self.loaded = {'which': which, **more}
        self.say(f'{which} page loaded')

    async def reload(self, **more):
        """The page again, with what it was loaded with but for more, and its packages picked."""
        await self.call('leave')
        files = dict(self.files)
        await self.load(**{**self.loaded, **more})
        for action, (path, more) in files.items():
            await self.pick(action, path, **more)

    async def pick(self, action, path, **more):
        """A package for an action's button; more as page.mjs's pick has it."""
        self.files[action] = path, more
        await self.call('pick', action=action, path=path, **more)

    async def press(self, action, **more):
        """Whether the page let it be pressed."""
        pressed = await self.call('press', action=action, **more)
        self.say(f'{action} pressed: {pressed}')
        return pressed

    async def until(self, want, seconds, what):
        async def look():
            async with self.changed:
                while not (found := want(self.facts)):
                    if self.failed:
                        raise self.failed
                    if self.gone:
                        raise AssertionError(f'the page has gone, before {what}')
                    await self.changed.wait()
                return found
        try:
            return await phone.within(seconds, look(), what)
        except phone.Timeout as late:
            raise phone.Timeout(f'{late}; the page says {json.dumps(self.facts)}') from None
