#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# A phone for tests, and the air between it and a watch in QEMU, on Google's Bumble
# (docs/development/testing.md, "A phone for QEMU").
#
#   Air      the virtual radio: one TCP port that takes boards, each connection a Bluetooth
#            controller of its own, as an HCI server such as the Android emulator's gives them
#   Watch    the firmware in QEMU by the screen bridge, joined to an Air: its console, and lines
#            for its simulator's commands
#   Phone    scans, connects, pairs with the numbers compared, and keeps the bond
#   Link     one connection of a Phone's: the companion service's Info, Inbox and Outbox, packets
#            both ways, and the web page's serial service
#   Session  the Janus Companion Protocol on a Link, with the reference implementation
#            (jcp.py): send(), request() and events
#   Player   what the phone plays, over a Session: tells the watch, and does what it asks for
#
# As a program it is a phone at the terminal; see --help.

import argparse
import asyncio
import collections
import contextlib
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import jcp  # noqa: E402

try:
    from bumble import controller, core, device, hci, keys, link, ll, pairing
    from bumble.transport import open_transport
    from bumble.transport.common import AsyncPipeSink, PacketParser
except ImportError as missing:
    raise SystemExit(f'phone.py needs Bumble (pip install bumble): {missing}') from missing


def uuid(n):
    return core.UUID(f'4a43{n:04x}-5a1e-4f7b-9d2c-6b0f3e8a71d5')


SERVICE, INFO, INBOX, OUTBOX = uuid(1), uuid(2), uuid(3), uuid(4)
SERIAL = core.UUID('00000000-0000-0000-6473-5f696c666973')
SERIAL_DATA = core.UUID('00000000-0000-0200-6473-5f696c666973')

# The states of phone/pairing (datacenter/include/datacenter/topics/phone.h)
IDLE, ASKING, WAITING, DONE, FAILED = range(5)


# How long to wait for what has no time of its own. It is only spent where something never comes,
# so it is made for a computer that is busy with other things: what the watch does in how long is
# for its own clock to say (Watch.when)
PATIENCE = 60


class Timeout(Exception):
    """What a test waited for did not come."""


async def within(seconds, awaitable, what):
    try:
        return await asyncio.wait_for(awaitable, seconds)
    except asyncio.TimeoutError:
        raise Timeout(f'{what}: not within {seconds} s') from None


# ---- the air

class Radio(controller.Controller):
    """
    A Bluetooth controller. Bumble's own lacks what the watch's has, and three things a host cannot
    do without: it leaves some commands without any answer, which stops the host, and it gives
    who scans the advertisement in place of the scan response.
    """

    le_acl_data_packet_length = 251
    total_num_le_acl_data_packets = 8
    # The other end acknowledges nothing any more, as only a radio made for it does: what the host
    # has sent never leaves the controller, and the connection stays
    unheard = False
    # What becomes of the 2M PHY each time the host asks for it, the last one for good: True, or False
    # where the other end has something else under way, None without a word about it, or an error code
    # where the controller does not even ask
    phy = (True,)
    phy_asked = 0
    # How many seconds each of the host's commands waits for its answer while there is a connection.
    # What the other end sends meanwhile is in front of it: the watch's controller has one queue for
    # answers and data, so a host that waits for the one has to go on taking the other
    behind = 0

    def send_hci_packet(self, packet):
        if self.unheard and isinstance(packet, hci.HCI_Number_Of_Completed_Packets_Event):
            return
        super().send_hci_packet(packet)

    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        # How many more data packets this one's host can be sent now, None if it does not say
        self.room = None
        # Those of its own host that the other end has no room for yet: its host has them back as
        # sent only once they are, and they are lost with the connection
        self.held = collections.deque()
        # The host's commands that wait
        self.late = collections.deque()
        self.answering = None

    def on_hci_acl_data_packet(self, packet):
        self.held.append(packet)
        self.on_room()

    def on_room(self):
        while self.held:
            mine = self.find_le_connection_by_handle(self.held[0].connection_handle)
            other = mine and self.link.find_le_controller(mine.peer_address)
            # Not at an end that has lost the connection, which never takes it
            if other and other.room is not None and mine.self_address in other.le_connections:
                if other.room == 0:
                    return
                other.room -= 1
            super().on_hci_acl_data_packet(self.held.popleft())

    def on_le_disconnected(self, connection, reason):
        self.held.clear()
        super().on_le_disconnected(connection, reason)

    def on_hci_command_packet(self, command):
        if self.late or (self.behind and self.le_connections):
            self.late.append(command)
            if not self.answering or self.answering.done():
                self.answering = asyncio.get_running_loop().create_task(self._answer_late())
            return
        self._answer(command)

    async def _answer_late(self):
        while self.late:
            await asyncio.sleep(self.behind)
            # One that comes from here on is behind this one still
            self._answer(self.late[0])
            self.late.popleft()

    def ask_interval(self, interval, latency=0, timeout=400):
        """The other end asks for another interval on the link layer, which this host is to answer."""
        for connection in self.le_connections.values():
            self.send_hci_packet(hci.HCI_LE_Remote_Connection_Parameter_Request_Event(
                connection_handle=connection.handle, interval_min=interval, interval_max=interval,
                max_latency=latency, timeout=timeout))

    def on_hci_le_remote_connection_parameter_request_reply_command(self, command):
        change = hci.HCI_LE_Connection_Update_Complete_Event(
            status=hci.HCI_ErrorCode.SUCCESS, connection_handle=command.connection_handle,
            connection_interval=command.interval_max, peripheral_latency=command.max_latency,
            supervision_timeout=command.timeout)
        asyncio.get_running_loop().call_soon(self.send_hci_packet, change)
        return hci.HCI_StatusAndConnectionHandleReturnParameters(
            hci.HCI_ErrorCode.SUCCESS, command.connection_handle)

    def _answer(self, command):
        # Bumble answers its synchronous ones, even if with a refusal
        if (not isinstance(command, hci.HCI_SyncCommand)
                and not hasattr(self, f'on_{command.name.lower()}')):
            self.on_hci_command(command)
            self._send_hci_command_status(hci.HCI_ErrorCode.UNKNOWN_HCI_COMMAND_ERROR,
                                          command.op_code)
            return
        super().on_hci_command_packet(command)

    def on_hci_le_remove_device_from_resolving_list_command(self, command):
        """The list is not looked at: the host finds out who a private address is."""
        self.send_hci_packet(hci.HCI_Command_Complete_Event(
            num_hci_command_packets=1, command_opcode=command.op_code,
            return_parameters=hci.HCI_StatusReturnParameters(hci.HCI_ErrorCode.SUCCESS)))

    def _send_if_there(self, event):
        """A controller has no event of a connection that has ended by then."""
        if self.find_le_connection_by_handle(event.connection_handle):
            self.send_hci_packet(event)

    def on_hci_le_set_data_length_command(self, command):
        there = self.find_le_connection_by_handle(command.connection_handle)
        if there:
            change = hci.HCI_LE_Data_Length_Change_Event(
                connection_handle=command.connection_handle, max_tx_octets=command.tx_octets,
                max_tx_time=command.tx_time, max_rx_octets=251, max_rx_time=2120)
            asyncio.get_running_loop().call_soon(self._send_if_there, change)
        return hci.HCI_StatusAndConnectionHandleReturnParameters(
            hci.HCI_ErrorCode.SUCCESS if there else
            hci.HCI_ErrorCode.UNKNOWN_CONNECTION_IDENTIFIER_ERROR, command.connection_handle)

    def on_hci_le_set_phy_command(self, command):
        self.phy_asked += 1
        answer = self.phy[min(self.phy_asked, len(self.phy)) - 1]
        if not self.find_le_connection_by_handle(command.connection_handle):
            answer = hci.HCI_ErrorCode.UNKNOWN_CONNECTION_IDENTIFIER_ERROR
        error = isinstance(answer, hci.HCI_ErrorCode)
        self._send_hci_command_status(answer if error else hci.HCI_ErrorCode.SUCCESS,
                                      command.op_code)
        if error or answer is None:
            return
        now = hci.Phy.LE_2M if answer else hci.Phy.LE_1M
        self.send_hci_packet(hci.HCI_LE_PHY_Update_Complete_Event(
            status=hci.HCI_ErrorCode.SUCCESS, connection_handle=command.connection_handle,
            tx_phy=now, rx_phy=now))

    def on_hci_le_create_connection_cancel_command(self, _command):
        """Bumble's goes on connecting, and lets the host connect to nobody else."""
        pending, self.pending_le_connection = self.pending_le_connection, None
        if not pending:
            return hci.HCI_StatusReturnParameters(hci.HCI_ErrorCode.COMMAND_DISALLOWED_ERROR)
        over = hci.HCI_LE_Connection_Complete_Event(
            status=hci.HCI_ErrorCode.UNKNOWN_CONNECTION_IDENTIFIER_ERROR, connection_handle=0,
            role=hci.Role.CENTRAL, peer_address_type=pending.peer_address.address_type,
            peer_address=pending.peer_address, connection_interval=0, peripheral_latency=0,
            supervision_timeout=0, central_clock_accuracy=0)
        asyncio.get_running_loop().call_soon(self.send_hci_packet, over)
        return hci.HCI_StatusReturnParameters(hci.HCI_ErrorCode.SUCCESS)

    def on_advertising_pdu(self, pdu):
        scanning = self.le_scan_enable
        if scanning and isinstance(pdu, ll.AdvInd):
            sender = self.link.find_le_controller(pdu.advertiser_address)
            response = sender.le_legacy_advertiser.scan_response_data if sender else b''
            kinds = hci.HCI_LE_Advertising_Report_Event.EventType
            for kind, data in ((kinds.ADV_IND, pdu.data), (kinds.SCAN_RSP, response)):
                self.send_hci_packet(hci.HCI_LE_Advertising_Report_Event([
                    hci.HCI_LE_Advertising_Report_Event.Report(
                        event_type=kind, address_type=pdu.advertiser_address.address_type,
                        address=pdu.advertiser_address, data=bytes(data), rssi=-50)]))
            self.le_scan_enable = False
        try:
            super().on_advertising_pdu(pdu)
        finally:
            self.le_scan_enable = scanning

    def lose(self, reason=hci.HCI_ErrorCode.CONNECTION_TIMEOUT_ERROR, both=True):
        """
        Out of range: each connection ends at both ends, as by its supervision timeout. Without
        both, at this end only, the other's timeout still to come, by its own lose().
        """
        for mine in list(self.le_connections.values()):
            other = self.link.find_le_controller(mine.peer_address)
            theirs = other and other.le_connections.get(mine.self_address)
            if both and theirs:
                other.on_le_disconnected(theirs, reason)
            self.on_le_disconnected(mine, reason)


class Board(asyncio.Protocol):
    """A host that has connected: H4 packets to and from a controller of its own."""

    def __init__(self, air):
        self.air = air
        self.radio = None
        self.wire = None
        self.parser = None

    def connection_made(self, transport):
        self.wire = transport
        self.radio = Radio(f'board {len(self.air.boards) + 1}', host_sink=self, link=self.air.link)
        self.parser = PacketParser(self.radio)
        self.air.boards.append(self)

    def data_received(self, data):
        self.parser.feed_data(data)

    def on_packet(self, packet):
        self.wire.write(packet)

    def close(self):
        self.wire.close()

    def connection_lost(self, _):
        # A board that is gone does not say goodbye on the air
        self.radio.lose()
        self.radio.le_legacy_advertiser.stop()
        self.air.link.remove_controller(self.radio)
        self.air.boards.remove(self)


class Files:
    """
    A board whose controller is a directory with two files in it, the bridge's --hci too, for a
    firmware built with janus,sim-hci (drivers/bluetooth/hci_sim_semihost.c): many times as fast as
    a Board's serial line. The files are for one start of the board, which close() ends.
    """

    # The data packets a controller has buffers for: a phone's wait until the board has taken one
    ROOM = 8

    def __init__(self, air, directory):
        self.air = air
        self.paths = [os.path.join(directory, name) for name in ('hci.in', 'hci.out')]
        for path in self.paths:
            with contextlib.suppress(FileNotFoundError):
                os.remove(path)
        self.into = open(self.paths[0], 'wb', buffering=0)
        os.mkfifo(self.paths[1], 0o600)
        self.out = os.open(self.paths[1], os.O_RDWR | os.O_NONBLOCK)
        self.rest = b''
        self.radio = Radio(f'board {len(air.boards) + 1}', host_sink=self, link=air.link)
        self.radio.room = self.ROOM
        air.boards.append(self)
        asyncio.get_running_loop().add_reader(self.out, self._read)

    def on_packet(self, packet):
        self.into.write(packet)

    def _read(self):
        self.rest += os.read(self.out, 65536)
        at, data = 0, self.rest
        while at < len(data):
            # A data packet taken; or a packet, a command's length a byte and data's two
            kind = data[at]
            head = {0: 1, hci.HCI_COMMAND_PACKET: 4, hci.HCI_ACL_DATA_PACKET: 5}[kind]
            if len(data) - at < head:
                break
            size = head
            if kind:
                size += int.from_bytes(data[at + 3:at + head], 'little')
            if len(data) - at < size:
                break
            if kind:
                self.radio.on_packet(data[at:at + size])
            else:
                self.radio.room += 1
                for other in self.air.link.controllers:
                    if other is not self.radio:
                        other.on_room()
            at += size
        self.rest = data[at:]

    def close(self):
        """The board is off, or restarts: it does not say goodbye on the air."""
        asyncio.get_running_loop().remove_reader(self.out)
        os.close(self.out)
        self.into.close()
        self.radio.host = None
        self.radio.lose()
        self.radio.le_legacy_advertiser.stop()
        self.air.link.remove_controller(self.radio)
        self.air.boards.remove(self)
        for path in self.paths:
            os.remove(path)


class Ether(link.LocalLink):
    """Bumble's own says of all data that it is from the sender's random address. A controller that
    connected from its public one is not heard then."""

    def send_acl_data(self, sender, to, transport, data):
        mine = sender.le_connections.get(to)
        other = self.find_le_controller(to)
        if transport != core.PhysicalTransport.LE:
            super().send_acl_data(sender, to, transport, data)
        elif mine and other:
            asyncio.get_running_loop().call_soon(other.on_link_acl_data, mine.self_address,
                                                 transport, data)


class Air:
    """The virtual radio. Boards connect to `where`, HOST:PORT, for a controller."""

    def __init__(self):
        self.link = Ether()
        self.boards = []
        self.server = None
        self.where = None

    async def open(self, host='127.0.0.1', port=0):
        self.server = await asyncio.get_running_loop().create_server(
            lambda: Board(self), host, port)
        self.where = '%s:%d' % self.server.sockets[0].getsockname()[:2]
        return self

    async def close(self):
        self.server.close()
        for board in list(self.boards):
            board.close()

    def drop(self):
        """The boards go out of range for a moment: every connection is lost, nobody says why."""
        for board in self.boards:
            board.radio.lose()


# ---- the watch

class Watch:
    """The firmware in QEMU. Its console goes to `log`, each line with the seconds since start."""

    # A line of the log, and a topic of "dc watch"
    STAMP = re.compile(r'\[ *(\d+\.\d+)\] <|\[(\d+) ms\] ')

    def __init__(self, air, bridge, firmware, flash, log=None):
        self.args = [bridge, '--hci', air.where if isinstance(air, Air) else air,
                     '--flash', flash, '--script', '-', firmware]
        self.log = log
        self.lines = []
        self.seen = 0
        self.more = asyncio.Condition()
        self.process = self.reader = None
        self.began = time.monotonic()

    async def start(self, ready='advertising as'):
        """Until the console says ready, which the link says last."""
        self.process = await asyncio.create_subprocess_exec(
            *self.args, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.STDOUT)
        self.reader = asyncio.create_task(self._read())
        await self.until(ready)
        return self

    async def _line(self, line):
        async with self.more:
            self.lines.append(line)
            self.more.notify_all()

    async def _read(self):
        # A log line goes out in one piece, but perhaps in the middle of a command's answer
        began = ''
        async for raw in self.process.stdout:
            line = raw.decode(errors='replace').rstrip('\r\n')
            if self.log:
                print(f'{time.monotonic() - self.began:8.3f} {line}', file=self.log, flush=True)
            if log_line := re.fullmatch(r'(.*?)(\[ *\d+\.\d+\] <\w{3}> .*)', line):
                began += log_line[1]
                await self._line(log_line[2])
            else:
                await self._line(began + line)
                began = ''
        await self._line(None)

    async def until(self, pattern, seconds=PATIENCE, fail='FATAL ERROR|ASSERTION FAIL'):
        """The next line that matches, after the last one this gave. A crash on the way raises."""
        async def look():
            async with self.more:
                while True:
                    while self.seen < len(self.lines):
                        line = self.lines[self.seen]
                        if line is None:
                            raise Timeout(f'the watch ended before "{pattern}"')
                        self.seen += 1
                        if found := re.search(pattern, line):
                            return found
                        if fail and re.search(fail, line):
                            raise AssertionError(f'the watch: {line}')
                    await self.more.wait()
        return await within(seconds, look(), f'"{pattern}" from the watch')

    async def every(self, *patterns, seconds=PATIENCE):
        """The next line for each pattern, in whatever order they come: for what two threads of the
        watch say of one thing."""
        found = {}
        while len(found) < len(patterns):
            left = [p for p in patterns if p not in found]
            line = (await self.until('|'.join(f'(?:{p})' for p in left), seconds)).string
            found |= {p: match for p in left if (match := re.search(p, line))}
        return [found[p] for p in patterns]

    async def when(self, pattern, seconds=PATIENCE):
        """The watch's own clock at the last line so far that matches, or at the next, in seconds.
        It starts again with the watch. What until() gives next stays what it was."""
        async def look():
            async with self.more:
                while True:
                    for line in reversed(self.lines):
                        if line and re.search(pattern, line) and (at := self.STAMP.search(line)):
                            return float(at[1]) if at[1] else int(at[2]) / 1000
                    await self.more.wait()
        return await within(seconds, look(), f'"{pattern}" with a time from the watch')

    async def sleep(self, seconds):
        """So long by the watch's own clock, to sit out one of its limits. It falls behind this
        computer's whenever QEMU gets no processor. What until() gives next comes after it."""
        async def uptime():
            await self.send('uptime')
            return int((await self.until(r'^uptime: (\d+) ms'))[1]) / 1000
        end = await uptime() + seconds
        while (left := end - await uptime()) > 0:
            await asyncio.sleep(left)

    async def send(self, line):
        """A command of the simulator's (main/sim/sim_cmd.c)."""
        self.process.stdin.write(f'x {line}\n'.encode())
        await self.process.stdin.drain()

    async def shot(self, path):
        """A picture of the screen as it is, a PNG."""
        async def there():
            while not path.exists():
                await asyncio.sleep(0.05)
        path.unlink(missing_ok=True)
        self.process.stdin.write(f'shot {path}\n'.encode())
        await self.process.stdin.drain()
        # The bridge says so as well, but only when it ends
        await within(PATIENCE, there(), f'{path} from the watch')

    async def type(self, text):
        """On the console, a character at a time as somebody would."""
        for c in text:
            self.process.stdin.write(f'type {c}\n'.encode())
            await self.process.stdin.drain()

    async def call(self, command, args='', seconds=PATIENCE):
        """A data center command's outcome, as datacenter.h has it."""
        await self.send(f'dc call {command} {args}'.rstrip())
        return await self.outcome(command, seconds)

    async def outcome(self, command, seconds=PATIENCE):
        return int((await self.until(rf'{command}: status=(-?\d+)', seconds))[1])

    async def pairing(self, state, seconds=PATIENCE):
        """The number phone/pairing has once it is in this state. Needs "dc watch phone/pairing"."""
        return int((await self.until(rf'phone/pairing: state={state} number=(\d+)', seconds))[1])

    async def answer(self, yes=True):
        return await self.call('phone/pair_reply', f'accept={int(yes)}')

    async def stop(self):
        """Power off, without a word to anybody."""
        if self.process and self.process.returncode is None:
            with contextlib.suppress(ProcessLookupError):
                self.process.terminate()
            await self.process.wait()
            await self.reader


# ---- the phone

class Asked(pairing.PairingDelegate):
    """What the phone's user is asked while pairing."""

    def __init__(self, phone, capability):
        super().__init__(capability)
        self.phone = phone

    async def compare_numbers(self, number, digits):
        self.phone.answer = asyncio.get_running_loop().create_future()
        self.phone.number.set_result(number)
        return await self.phone.answer


Found = collections.namedtuple('Found', 'address advertisement response')


class Phone:
    """A phone. Its bonds last as long as the object, over connections and restarts of the watch."""

    CAPABILITY = pairing.PairingDelegate.IoCapability

    def __init__(self, name='Test phone', address='F0:F1:F2:F3:F4:F5', private=False,
                 capability=CAPABILITY.DISPLAY_OUTPUT_AND_YES_NO_INPUT, sc=True, mitm=True,
                 bonding=True, public=None):
        self.config = device.DeviceConfiguration()
        self.config.name = name
        self.config.address = hci.Address(address)
        # As phones do: an address that changes, and the key that tells it is the same phone
        self.config.le_privacy_enabled = private
        self.config.le_rpa_timeout = 0
        self.config.irk = bytes(range(10)) + bytes(self.config.address) if private else bytes(16)
        self.pairing = {'sc': sc, 'mitm': mitm, 'bonding': bonding}
        # As computers do: an address of the controller's own to connect with, on an Air only
        self.public = public
        self.capability = capability
        self.number = self.answer = None
        self.device = self.wire = self.radio = None

    async def start(self, where):
        """On an Air, or with a controller by Bumble's names, such as tcp-client:HOST:PORT."""
        if isinstance(where, Air):
            self.radio = Radio(self.config.name, link=where.link, public_address=self.public)
            source, sink = self.radio, AsyncPipeSink(self.radio)
        else:
            self.wire = await open_transport(where)
            source, sink = self.wire.source, self.wire.sink
        self.device = device.Device.from_config_with_hci(self.config, source, sink)
        self.device.keystore = keys.MemoryKeyStore()
        self.device.pairing_config_factory = lambda _: pairing.PairingConfig(
            delegate=Asked(self, self.capability), **self.pairing)
        await self.device.power_on()
        return self

    async def new_address(self):
        """The private address changes, as it does every few minutes."""
        address = hci.Address.generate_private_address(self.config.irk)
        self.device.random_address = address
        await self.device.send_sync_command(
            hci.HCI_LE_Set_Random_Address_Command(random_address=address))

    async def forget(self):
        """The phone's user removes the watch: only this side knows."""
        await self.device.keystore.delete_all()

    async def scan(self, service=SERVICE, seconds=PATIENCE):
        """The first watch that has the service in what it advertises or answers a scan with."""
        parts = {}
        found = asyncio.get_running_loop().create_future()
        lists = (core.AdvertisingData.COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS,
                 core.AdvertisingData.INCOMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS)

        # The reports themselves: Bumble's advertisements have both kinds in one
        def heard(report):
            heard_now = device.Advertisement.from_advertising_report(report)
            both = parts.setdefault(str(report.address), [None, None])
            both[heard_now.is_scan_response] = heard_now.data
            if None in both or found.done():
                return
            if any(service in (data.get(kind) or []) for data in both for kind in lists):
                found.set_result(Found(report.address, *both))

        self.device.host.on('advertising_report', heard)
        # A controller that can do both takes only one of the two kinds of commands, and connecting
        # goes by the newer
        legacy = not self.device.supports_le_extended_advertising
        await self.device.start_scanning(legacy=legacy)
        try:
            return await within(seconds, found, f'an advertisement with {service}')
        finally:
            await self.device.stop_scanning(legacy=legacy)
            self.device.host.remove_listener('advertising_report', heard)

    async def connect(self, found=None, mtu=517, seconds=PATIENCE):
        """To what scan() found, or to the first watch there is. No MTU is asked for if None."""
        found = found or await self.scan()
        own = hci.OwnAddressType.PUBLIC if self.public else hci.OwnAddressType.RANDOM
        connection = await within(
            seconds, self.device.connect(found.address, own_address_type=own), 'a connection')
        to_watch = Link(self, connection)
        if mtu:
            await within(seconds, to_watch.peer.request_mtu(mtu), 'the MTU')
        return to_watch


class Link:
    """One connection to the watch. packets ends with None once the connection is over."""

    def __init__(self, phone, connection):
        self.phone = phone
        self.connection = connection
        self.peer = device.Peer(connection)
        self.packets = asyncio.Queue()
        self.reason = None
        self.gone = asyncio.Event()
        self.found = {}
        connection.on('disconnection', self._over)

    def _over(self, reason):
        self.reason = reason
        self.gone.set()
        self.packets.put_nowait(None)

    @property
    def mtu(self):
        return self.peer.gatt_client.mtu

    @property
    def packet(self):
        """The longest packet either way."""
        return self.mtu - 3

    async def characteristic(self, service, characteristic):
        if characteristic not in self.found:
            for s in await self.peer.discover_service(service):
                for c in await s.discover_characteristics():
                    self.found[c.uuid] = c
        if characteristic not in self.found:
            raise LookupError(f'the watch has no {characteristic}')
        return self.found[characteristic]

    async def info(self):
        return await (await self.characteristic(SERVICE, INFO)).read_value()

    async def subscribe(self, service=SERVICE, characteristic=OUTBOX, on_packet=None):
        """To Outbox: a session of the companion begins. Or to another, with a call for each."""
        outbox = await self.characteristic(service, characteristic)
        await outbox.subscribe(on_packet or self.packets.put_nowait)

    async def unsubscribe(self):
        await (await self.characteristic(SERVICE, OUTBOX)).unsubscribe(force=True)

    async def write(self, packet, response=False):
        """One packet into Inbox."""
        inbox = await self.characteristic(SERVICE, INBOX)
        await inbox.write_value(packet, with_response=response)

    async def read(self, seconds=PATIENCE):
        """The next packet out of Outbox."""
        packet = await within(seconds, self.packets.get(), 'a packet from the watch')
        if packet is None:
            raise ConnectionError(f'the connection is over ({self.reason:#x})')
        return bytes(packet)

    async def pair(self, compare=None, seconds=PATIENCE):
        """
        Pair. The number is phone.number's once the phone shows it, and phone.answer waits for the
        user's yes or no, which compare(number) gives if there is one.
        """
        self.phone.number = asyncio.get_running_loop().create_future()

        async def user():
            yes = await compare(await self.phone.number)
            self.phone.answer.set_result(yes)

        pairing_ends = asyncio.ensure_future(self.connection.pair())
        asked = asyncio.ensure_future(user()) if compare else None
        try:
            done, _ = await asyncio.wait({pairing_ends, asked} - {None}, timeout=seconds,
                                         return_when=asyncio.FIRST_COMPLETED)
            if asked in done:
                asked.result()
            await within(seconds, pairing_ends, 'the end of the pairing')
        except asyncio.CancelledError:
            if not self.gone.is_set():
                raise
            raise ConnectionError(f'the connection is over ({self.reason:#x})') from None
        finally:
            pairing_ends.cancel()
            if asked:
                asked.cancel()

    async def encrypt(self, seconds=PATIENCE):
        """With the key of the bond."""
        await within(seconds, self.connection.encrypt(), 'encryption')

    async def disconnect(self):
        if not self.gone.is_set():
            await self.connection.disconnect()
            await self.over()

    async def over(self, seconds=PATIENCE):
        """The reason the connection ended for, once it has."""
        await within(seconds, self.gone.wait(), 'the end of the connection')
        return self.reason


class Session:
    """
    The Janus Companion Protocol on a Link that is encrypted: packets, credit and requests. What
    a message says is for the caller: Hello first, then limits() with what the watch answered.
    """

    def __init__(self, to_watch, window=8, max_message=4096):
        self.link = to_watch
        self.endpoint = jcp.Endpoint(to_watch.packet, window, max_message)
        self.events = asyncio.Queue()
        self.requests = asyncio.Queue()
        self.closed = asyncio.get_running_loop().create_future()
        self.waiting = {}
        self.last = 0
        self.task = None

    async def open(self):
        await self.link.subscribe()
        self.task = asyncio.create_task(self._run())
        return self

    def limits(self, window, max_message):
        """What the watch takes, from the next message on; and from then on our own holds."""
        self.endpoint.limits(window, max_message)

    async def _flush(self):
        for packet in self.endpoint.out.packets():
            await self.link.write(packet)

    async def send(self, message, channel=0):
        self.endpoint.out.queue(jcp.encode_message(message), channel)
        await self._flush()

    async def request(self, service, method, payload=b'', seconds=PATIENCE, channel=0):
        """The response, a jcp.Message."""
        self.last = self.last % 0xffff + 1
        number = self.last
        answer = self.waiting[number] = asyncio.get_running_loop().create_future()
        try:
            await self.send(jcp.Message(jcp.Kind.REQUEST, 0, service, method, number, payload),
                            channel)
            return await within(seconds, answer, f'the answer to {service}.{method}')
        finally:
            del self.waiting[number]

    async def respond(self, request, payload=b'', status=jcp.Status.OK):
        """To one of the watch's, out of requests."""
        await self.send(jcp.Message(jcp.Kind.RESPONSE, status, request.service, request.method,
                                    request.id, payload))

    async def _take(self, packet):
        whole = self.endpoint.receive(packet)
        if whole:
            message = jcp.decode_message(whole[1])
            if message.kind == jcp.Kind.EVENT:
                self.events.put_nowait(message)
            elif message.kind == jcp.Kind.REQUEST:
                self.requests.put_nowait(message)
            elif message.id in self.waiting:
                self.waiting[message.id].set_result(message)
        if credit := self.endpoint.into.credit():
            await self.link.write(credit)
        await self._flush()

    async def _run(self):
        end = ConnectionError('the connection is over')
        try:
            while (packet := await self.link.packets.get()) is not None:
                await self._take(bytes(packet))
        except jcp.Close as close:
            end = close
            if not close.received:
                await self.link.write(jcp.close_packet(close.reason))
        self.closed.set_result(end)
        for answer in self.waiting.values():
            if not answer.done():
                answer.set_exception(end)

    async def close(self, reason=jcp.Reason.DONE):
        """Say goodbye, and disconnect."""
        await self.link.write(jcp.close_packet(reason))
        await self.link.disconnect()


class Player:
    """
    What a phone plays, over a Session whose Hello lists the service media (0x0011). The messages
    are the caller's: message(name) gives a class of the schemas'. set() tells the watch of a
    change, and serve() does what the watch asks for, as a task: play, pause, the volume, a
    track further or back among `tracks`, and the bytes of a cover out of `covers`.
    """

    PLAY, PAUSE, NEXT, PREVIOUS, VOLUME = range(1, 6)

    def __init__(self, session, message, tracks=(), covers=None, piece=4000):
        self.session, self.message = session, message
        # Each a dict of what MediaState has of a track
        self.tracks, self.at = list(tracks), 0
        self.covers = covers or {}
        self.piece = piece
        self.state = message('MediaState')()
        # What the watch asked for: (action, value), FollowRequest, and (cover, offset, size)
        self.commands, self.follows, self.reads = asyncio.Queue(), asyncio.Queue(), []
        # Cleared, no piece of a cover is answered until it is set again
        self.gives = asyncio.Event()
        self.gives.set()
        # The watch's requests of other services
        self.others = asyncio.Queue()

    async def set(self, **fields):
        """Change what plays and tell the watch. The status it answers with."""
        for name, value in fields.items():
            setattr(self.state, name, value)
        answer = await self.session.request(jcp.Service.MEDIA, 1, self.state.SerializeToString())
        return answer.status

    async def track(self, at):
        """Play a track from its start."""
        self.at = at % len(self.tracks)
        return await self.set(**{'status': 3, 'playing': True, 'position_ms': 0,
                                 'can_next': True, 'can_previous': True, **self.tracks[self.at]})

    async def _command(self, request):
        command = self.message('MediaCommand').FromString(request.payload)
        await self.session.respond(request)
        if command.action in (self.PLAY, self.PAUSE):
            await self.set(playing=command.action == self.PLAY)
        elif command.action == self.VOLUME:
            await self.set(volume=command.value)
        else:
            await self.track(self.at + (1 if command.action == self.NEXT else -1))
        self.commands.put_nowait((command.action, command.value))

    async def _cover(self, request):
        wanted = self.message('ReadCoverRequest').FromString(request.payload)
        self.reads.append((wanted.cover, wanted.offset, wanted.size))
        await self.gives.wait()
        if wanted.cover not in self.covers:
            await self.session.respond(request, status=jcp.Status.NOT_FOUND)
            return
        whole = self.covers[wanted.cover]
        until = wanted.offset + min(wanted.size, self.piece)
        await self.session.respond(request, self.message('ReadCoverResponse')(
            total=len(whole), data=whole[wanted.offset:until]).SerializeToString())

    async def serve(self):
        """Until it is cancelled. A cover that waits holds nothing else up."""
        async with asyncio.TaskGroup() as doing:
            while True:
                request = await self.session.requests.get()
                if request.service != jcp.Service.MEDIA:
                    self.others.put_nowait(request)
                elif request.method == 2:
                    doing.create_task(self._command(request))
                elif request.method == 3:
                    self.follows.put_nowait(
                        self.message('FollowRequest').FromString(request.payload))
                    await self.session.respond(request)
                else:
                    doing.create_task(self._cover(request))


# ---- at the terminal

def show(found):
    print(found.address)
    for name, data in ('advertisement', found.advertisement), ('scan response', found.response):
        print(f'  {name}: {data.to_string(", ")}')


async def compare(number):
    line = await asyncio.to_thread(input, f'does the watch show {number:06d}? [y/n] ')
    return line.strip().lower().startswith('y')


async def terminal(args):
    where = args.controller
    if where is None:
        host, _, port = args.listen.rpartition(':')
        where = await Air().open(host, int(port))
        print(f'start the watch with --hci {where.where}', flush=True)
    if args.do == 'air':
        await asyncio.Event().wait()
    phone = await Phone(args.name, private=args.private).start(where)
    found = await phone.scan(SERIAL if args.any else SERVICE, args.wait)
    show(found)
    if args.do == 'scan':
        return
    to_watch = await phone.connect(found, args.mtu)
    print(f'connected, MTU {to_watch.mtu}, info {(await to_watch.info()).hex(" ")}', flush=True)
    if args.do in ('pair', 'packets'):
        await to_watch.pair(compare)
        print('paired', flush=True)
    if args.do == 'packets':
        await to_watch.subscribe()
        for text in args.packet:
            await to_watch.write(bytes.fromhex(text))
        while True:
            print((await to_watch.read(3600)).hex(' '), flush=True)
    await to_watch.disconnect()


def main():
    p = argparse.ArgumentParser(
        description='A phone for a watch in QEMU, or only the air between the two.')
    p.add_argument('do', choices=['air', 'scan', 'info', 'pair', 'packets'],
                   help='air: only give the watch a controller. scan: say what it advertises. '
                        'info: connect too, and read Info. pair: pair too. packets: subscribe '
                        'too, write each PACKET, and print what comes')
    p.add_argument('packet', nargs='*', help='packets for the watch, in hex')
    p.add_argument('--listen', default='127.0.0.1:6402', metavar='HOST:PORT',
                   help='where the watch finds its controller (%(default)s)')
    p.add_argument('--controller', metavar='TRANSPORT',
                   help="the phone's own controller, by Bumble's names, such as "
                        'tcp-client:127.0.0.1:6402 for a server that the watch is on as well')
    p.add_argument('--name', default='Test phone', help="the phone's name")
    p.add_argument('--private', action='store_true', help='with a private address, as phones have')
    p.add_argument('--mtu', type=int, default=517, help='the MTU to ask for (%(default)s)')
    p.add_argument('--any', action='store_true', help='a watch without the companion will do')
    p.add_argument('--wait', type=float, default=60, metavar='S',
                   help='how long to look for the watch (%(default)s s)')
    try:
        asyncio.run(terminal(p.parse_args()))
    except (Timeout, ConnectionError) as end:
        raise SystemExit(str(end)) from None
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
