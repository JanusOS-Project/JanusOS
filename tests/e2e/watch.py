# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The watch of tests/e2e/: JBM and JanusOS, each a start of QEMU, one after the other on one flash
# file, as the watch's boot loader and JBM's trampoline start them. It is jbm/tests/boot_chain.py's
# watch, but
#
#   - which program runs is read out of the slot it starts from: the bytes there have to be, whole,
#     those of one of the programs the test was given, whose ELF QEMU then runs. A slot that holds
#     anything else is a watch that is dead, or in the hands of its own firmware
#   - it goes on by itself, start after start, while a page is at it (browser.py), until it is
#     switched off
#
#   Program  a build: its ELF, its image, its /sys
#   Chip     the flash file: boot_chain.py's, with JanusOS's slots and /sys, and what is in it
#   Watch    the one that runs

import asyncio
import contextlib
import importlib.util
import os
import re
import signal
import tempfile
import time
import zlib

import phone  # tools/companion/, which browser.py has put on the path

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    'boot_chain', os.path.join(HERE, '..', '..', 'jbm', 'tests', 'boot_chain.py'))
boot_chain = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(boot_chain)
simnand, vendor_watch = boot_chain.simnand, boot_chain.vendor_watch

PAGE, BLOCK = boot_chain.PAGE, boot_chain.BLOCK
# JanusOS's slots as the boot record numbers them (boot/record.h, enum boot_target)
JANUS = {'A': 0, 'B': 1}
# How the watch is: running, switched off, or what it would start next is not a program of ours
ON, OFF, VENDOR, DEAD = 'on', 'off', "in its own firmware", 'dead'
# A watch with the link's session, built for tests, asks on its console whether a page may use it
QUESTION = re.compile(r'TEST: allow the client with the number (\d{6})\?')
# Whole starts in a row that nobody may need to get anywhere: more are a watch that is stuck
MOST_STARTS = 40


class Program:
    """A build of JBM or JanusOS: its directory, as west has it."""

    def __init__(self, name, build):
        self.name = name
        self.elf = os.path.join(build, 'zephyr', 'zephyr.elf')
        self.bin = os.path.join(build, 'zephyr', 'zephyr.bin')
        with open(self.bin, 'rb') as f:
            self.image = f.read()
        self.sys = os.path.join(build, 'sys.img')
        self.is_janus = os.path.exists(self.sys)
        kind = b'JanusOS ' if self.is_janus else b'Janus Boot Manager '
        self.version = re.search(kind + rb'(\d[\x20-\x7e]*)\0', self.image)[1].decode()


class Chip(boot_chain.Flash):
    def __init__(self, path, layout):
        super().__init__(path, layout['boot_record'][0])
        self.layout = layout
        self.jbm_slots = {'A': layout['jbm_a'], 'B': layout['jbm_b']}

    def region(self, name):
        off, size = self.layout[name]
        return self.read(off, size)

    def slots(self):
        """Of JanusOS, as record() has JBM's."""
        return self.record(JANUS)

    def program(self, programs, off):
        """The one whose image is at off, whole, or None."""
        head = self.read(off, PAGE)
        for p in programs:
            if p.image.startswith(head) and self.reads(off, len(p.image)) and \
                    self.read(off, len(p.image)) == p.image:
                return p
        return None

    def holds_sys(self, image):
        """Whether /sys is the image, page for page: one all 0xff there is erased here."""
        off = self.layout['sys'][0]
        with open(image, 'rb') as f, self.nand() as n:
            for page in range(off // PAGE, (off + os.path.getsize(image)) // PAGE):
                if n.page(page) != f.read(PAGE).ljust(PAGE, b'\xff'):
                    return False
        return self.reads(off, os.path.getsize(image))

    def state(self):
        """All of the chip a program could have changed, to be compared by changes()."""
        with self.nand() as n:
            return ({p: zlib.crc32(n.page(p)) for p in range(simnand.PAGES) if n.is_written(p)},
                    bytes(n.worn), n.odd[:n.odd_count])

    def changes(self, before):
        """Where the chip is another than at that state(), by the names of its parts."""
        now = self.state()
        pages = sorted(p for p in now[0].keys() | before[0].keys()
                       if now[0].get(p) != before[0].get(p))
        parts = {}
        for page in pages:
            at = page * PAGE
            name = next((n for n, (off, size) in self.layout.items() if off <= at < off + size),
                        'none')
            parts.setdefault(name, []).append(hex(at))
        if now[1:] != before[1:]:
            parts['worn or torn'] = [now[1:], before[1:]]
        return parts


class Start:
    """One start: the program, its slot and by what it was started; its console, how it ended."""

    def __init__(self, number, program, slot, by, log):
        self.number, self.program, self.slot, self.by, self.log = number, program, slot, by, log
        self.status = None


class Watch:
    """
    The watch on a flash file. on() has it start and go on by itself, off() takes the power away.
    `lines` is the console, all starts in one, each line (start, text); until() waits for one.
    """

    def __init__(self, air, setup, chip, programs, out, log):
        self.air, self.chip, self.programs, self.out, self.log = air, chip, programs, out, log
        self.bridge = setup['bridge']
        self.state = OFF
        self.why = ''
        self.lines, self.starts, self.cuts = [], [], 0
        # How many starts there were when the power was last put on
        self.before = 0
        self.news = asyncio.Condition()
        self.seen = 0
        # Of JBM's or JanusOS's slots, the one a program exited for, started next
        self.handed = None
        self.task = self.process = self.controller = None
        # Called with the number the watch asks its user to compare, if it is built to ask
        self.asked = None
        # Called with why, once nothing starts the watch again: nobody waits for that by itself;
        # and each why, as no case is good with one, whatever it waited for
        self.died = None
        self.deaths = []
        # phone.Radio.behind of the controller, from the next start on
        self.behind = 0
        # A power cut to come: the program whose start has it, and simnand's words for it
        self.armed = None
        self.files = tempfile.mkdtemp(prefix='janus-e2e.', dir='/dev/shm')
        # The RAM, which a reset keeps and the power takes with it
        self.ram = os.path.join(self.files, 'ram')

    # ---- power

    def on(self):
        self.state, self.why = ON, ''
        self.before = len(self.starts)
        self.task = asyncio.create_task(self._live())

    async def off(self):
        """The power goes: nothing is kept but the flash."""
        self.state = OFF
        if self.process and self.process.returncode is None:
            with contextlib.suppress(ProcessLookupError):
                self.process.send_signal(signal.SIGTERM)
        if self.task:
            await self.task
            self.task = None
        self._power_gone()

    def _power_gone(self):
        self.handed = None
        with contextlib.suppress(FileNotFoundError):
            os.remove(self.ram)
        self.chip.retain(0, 0, 0, 0)

    async def close(self):
        await self.off()
        os.rmdir(self.files)

    def arm(self, program, *words):
        """
        The power to go, once, in a write or erase of the program that is called so, in the first of
        its starts that makes as many, as tools/simnand.py's cut has it: arm('jbm', 3, 'write',
        'at', off, length).
        """
        self.armed = program, words

    # ---- what the boot loader and the trampoline do

    def next(self):
        """What is started now: (program, slot, by what); None if it is none of ours."""
        if self.handed:
            (janus, slot), self.handed, by = self.handed, None, 'handoff'
        elif not self.chip.starts():
            self.state, self.why = DEAD, 'the table at 0x0 does not read: the ROM starts nothing'
            return None
        else:
            janus, (slot, by) = False, self.chip.loader()
        off = self.chip.layout[f'code_{slot.lower()}'][0] if janus else self.chip.slot(slot)[0]
        if by == 'handoff':
            state, _, _, own = self.chip.retained()
            target = (JANUS if janus else boot_chain.TARGET)[slot]
            self.chip.retain(state, boot_chain.HANDOFF_MAGIC, target, own)
        if not janus:
            self.chip.started_from(off)
        program = self.chip.program(self.programs, off)
        if program is None:
            mine = self.chip.read(off, 64).startswith(vendor_watch.VENDOR)
            self.state = VENDOR if mine else DEAD
            self.why = f'slot {slot}, by {by}'
            return None
        if program.is_janus != janus:
            self.state, self.why = DEAD, f'{program.name} in slot {slot}, by {by}'
            return None
        return program, slot, by

    async def _live(self):
        try:
            while self.state == ON:
                if len(self.starts) - self.before > MOST_STARTS:
                    self.state, self.why = DEAD, f'{MOST_STARTS} starts, and no end'
                elif start := self.next():
                    await self._start(*start)
                await self._line(None, None)
        except Exception as e:
            self.state, self.why = DEAD, f'the test itself failed: {e!r}'
            raise
        finally:
            if self.state == DEAD:
                self.log(f'the watch is dead: {self.why}')
                self.deaths.append(self.why)
                if self.died:
                    self.died(self.why)

    async def _start(self, program, slot, by):
        number = len(self.starts) + 1
        s = Start(number, program, slot, by,
                  os.path.join(self.out, f'{number:02}-{program.name}-{slot}.log'))
        self.starts.append(s)
        self.log(f'start {number}: {program.name}, slot {slot}, by {by}')
        if self.armed and self.armed[0] == program.name:
            with self.chip.nand() as n:
                simnand.cut(n, [*map(str, self.armed[1]), 'stop'])
        self.controller = phone.Files(self.air, self.files)
        self.controller.radio.behind = self.behind
        self.process = await asyncio.create_subprocess_exec(
            self.bridge, '--no-sys', '--no-reboot', '--ram', self.ram, '--hci', self.files,
            '--script', '-', '--flash', self.chip.path, program.elf,
            stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.STDOUT)
        began = time.monotonic()
        with open(s.log, 'w') as log:
            async for raw in self.process.stdout:
                text = raw.decode(errors='replace').rstrip('\r\n')
                print(f'{time.monotonic() - began:8.3f} {text}', file=log, flush=True)
                if m := re.match(r'bridge: QEMU exited, status (-?\d+)$', text):
                    s.status = int(m[1])
                elif m := re.search(r'boot: trial (janus|jbm) ([AB])$', text):
                    self.handed = m[1] == 'janus', m[2]
                await self._line(s, text)
        await self.process.wait()
        self.controller.close()
        self.controller = None
        if self.state != ON:
            return
        if s.status in (boot_chain.EXIT_TRIAL, boot_chain.EXIT_JBM):
            return
        self.handed = None
        if s.status == boot_chain.EXIT_CUT:
            self.log(f'start {number}: the power went in a write')
            self.cuts += 1
            self.armed = None
            self._power_gone()
        elif s.status == 0:
            self.log(f'start {number}: reset')
        else:
            self.state, self.why = DEAD, f'QEMU ended with {s.status}: {s.log}'

    # ---- the console

    async def _line(self, start, text):
        """A line of a start's console, or None and None for something else to look at."""
        async with self.news:
            self.lines.append((start, text))
            self.news.notify_all()
        if text and self.asked and (m := QUESTION.search(text)):
            self.asked(m[1])

    async def until(self, pattern, seconds=120):
        """The next line that matches, after the last one this gave."""
        async def look():
            async with self.news:
                while True:
                    while self.seen < len(self.lines):
                        _, text = self.lines[self.seen]
                        self.seen += 1
                        if text and (m := re.search(pattern, text)):
                            return m
                    if self.state != ON:
                        raise AssertionError(f'the watch is {self.state}, {self.why}, before '
                                             f'"{pattern}"')
                    await self.news.wait()
        return await phone.within(seconds, look(), f'"{pattern}" from the watch')

    def said(self, pattern, since=0):
        """The lines so far that match, from the start numbered since on."""
        return [text for s, text in self.lines
                if s and s.number >= since and re.search(pattern, text)]

    def lose(self, both=True):
        """The page's link out of range, at the watch's end at least."""
        self.controller.radio.lose(both=both)

    async def type(self, text):
        """On the console, as somebody would."""
        self.process.stdin.write(f'type {text}\n'.encode())
        await self.process.stdin.drain()

    async def keys(self, way):
        """The crown and the side key, both, 'down' or 'up'."""
        for key in ('crown', 'side'):
            self.process.stdin.write(f'k {key} {way}\n'.encode())
        await self.process.stdin.drain()

    async def tell(self, line):
        """A command of the simulator's (main/sim/sim_cmd.c, jbm/sim/sim_cmd.c)."""
        self.process.stdin.write(f'x {line}\n'.encode())
        await self.process.stdin.drain()
