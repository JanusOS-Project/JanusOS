# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# What each case of flows.py is made of: the builds and their packages (Setup), and one watch with
# one page at it, what a user does there, and what is to be true of the flash file after (Case).

import asyncio
import collections
import copy
import os
import random
import re
import struct
import subprocess
import sys
import time
import zlib

import browser
import phone
import watch
from watch import BLOCK, PAGE, boot_chain, simnand, vendor_watch

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')
# A watch a case can be of: its name in jbm/tests/vendor_watch.py and tools/gen_ftab.py, its key at
# the page and in a package, and what the names of its builds and its cases begin with
Model = collections.namedtuple('Model', 'name key prefix')
PROMAX, ULTRA3 = Model('promax', 'hk10promax', ''), Model('ultra3', 'hk10ultra3', 'ultra3-')
# JBM's screens, as the page has them (jbm/session/include/jbm/session/view.h)
MENU, WAITING, ERROR = 11, 6, 14
# A table's image headers, one for each partition from the third on, its length first (boot/ftab.h)
IMAGES, IMAGE = 0x1000, 512
# The slot that runs, as the backup table's state has it
RUNNING = {'A': 1, 'B': 2}
# As often as somebody connects by hand, or restarts the watch, before they give up
CONNECTS = 12
RESTARTS = ('to-jbm', 'reboot')


def expect(cond, what):
    if not cond:
        raise AssertionError(what)


def sealed(f):
    """By the page's facts: a link that is not would be a watch that lets anybody write to it."""
    trust = f.get('trust')
    expect(trust == 'sealed', f'the link to {f["version"]} is {trust}, not sealed')


class Setup:
    """What every case has: the builds, the packages made of them, the watch's layout."""

    NAMES = ('jbm', 'jbm-next', 'jbm-hang', 'janus', 'janus-next', 'janus-crash', 'janus-hang',
             'ultra3-jbm', 'ultra3-jbm-next', 'ultra3-janus', 'ultra3-janus-next')
    # Those whose /sys is to be another one than that of the watch's janus
    OTHER_SYS = ('janus-next', 'janus-hang', 'ultra3-janus-next')

    def __init__(self, args):
        self.args = args
        self.programs = {n: watch.Program(n, os.path.join(args.builds, f'e2e-{n}'))
                         for n in self.NAMES
                         if os.path.isdir(os.path.join(args.builds, f'e2e-{n}'))}
        self.jbm = os.path.join(args.builds, 'e2e-jbm')
        self.bridge = os.path.join(self.jbm, 'bridge', 'janus_bridge')
        with open(os.path.join(self.jbm, 'zephyr', 'zephyr.dts')) as f:
            self.layout = {m[1]: (int(m[2], 0), int(m[3], 0)) for m in re.finditer(
                r'(\w+)_partition: partition@\w+ \{[^}]*?reg = < (\w+) (\w+) >', f.read())}
        # What is made of the builds is made once for each of them
        self.made = os.path.join(args.out, f'made-{self._key():08x}')
        os.makedirs(self.made, exist_ok=True)
        for name in self.OTHER_SYS:
            if name in self.programs:
                p = self.programs[name]
                p.sys = self.make(f'{name}.sys', lambda path, p=p: self._other_sys(p.sys, path))

    def taken_over(self, model):
        """The file with such a watch with JanusOS on it (Case.taken_over())."""
        return os.path.join(self.made, f'{model.prefix}taken-over.bin')

    def programs_of(self, model):
        """
        The programs by the names a case of that watch has for them: those made for it plain,
        'jbm-next', the other watch's with its name before, 'promax-jbm-next'.
        """
        named = {}
        for build, program in self.programs.items():
            its = ULTRA3 if build.startswith(ULTRA3.prefix) else PROMAX
            p = copy.copy(program)
            p.build, p.model, p.own = build, its, its is model
            p.name = ('' if p.own else f'{its.name}-') + build.removeprefix(its.prefix)
            named[p.name] = p
        return named

    def _key(self):
        crc = 0
        for name in sorted(self.programs):
            p = self.programs[name]
            crc = zlib.crc32(p.image, crc)
            if p.is_janus:
                with open(p.sys, 'rb') as f:
                    crc = zlib.crc32(f.read(), crc)
        return crc

    def make(self, name, make):
        """The file of that name in made, made by make(path) if it is not there yet: whole or not
        at all, as others may run at the same time."""
        path = os.path.join(self.made, name)
        if not os.path.exists(path):
            part = f'{path}.{os.getpid()}'
            make(part)
            os.replace(part, path)
        return path

    def _other_sys(self, path, to):
        """
        A /sys that JanusOS reads as the one at path, and JBM takes for another: something in one
        page of each 128 KB that no file of it uses.
        """
        some = random.Random(2)
        with open(path, 'rb') as f:
            image = bytearray(f.read())
        free = [at for at in range(0, len(image), BLOCK)
                if image[at:at + BLOCK] == b'\xff' * BLOCK]
        expect(len(free) > 8, f'{path} has {len(free)} free blocks')
        for at in free:
            page = at + some.randrange(BLOCK // PAGE) * PAGE
            image[page:page + PAGE] = some.randbytes(PAGE)
        with open(to, 'wb') as f:
            f.write(image)

    def package(self, kind, p, key=None):
        """
        A package of a case's program: 'install', a JanusOS with its /sys, 'code', its program
        alone, or 'self-update', a JBM. It says that it is for the watch the program is made for,
        or for that of the key.
        """
        key = key or p.model.key
        what = ['--jbm', p.bin] if kind == 'self-update' else ['--hcpu', p.bin]
        if kind == 'install':
            what += ['--res', p.sys]
        return self.make(f'{p.build}-{kind}-{key}.zip', lambda path: subprocess.run(
            ['node', os.path.join(ROOT, 'tools', 'webota', 'mkpkg.mjs'), *what, '--model', key,
             '-o', path], check=True, stdout=subprocess.DEVNULL))


class Case:
    """A watch, the Pro Max or the one given, and a page at it."""

    def __init__(self, setup, name, model=PROMAX):
        self.setup, self.name, self.model = setup, name, model
        self.programs = setup.programs_of(model)
        self.out = os.path.join(setup.args.out, name)
        os.makedirs(self.out, exist_ok=True)
        for old in os.listdir(self.out):
            os.remove(os.path.join(self.out, old))
        self.console = open(os.path.join(self.out, 'case.log'), 'w')
        self.began = time.monotonic()
        self.chip = watch.Chip(os.path.join(self.out, 'flash.bin'), setup.layout)
        self.random = random.Random(f'{setup.args.seed}/{name}')
        self.air = self.watch = self.page = None
        self.fixed = None
        # Nothing on the watch's screen, so that a page is let in with its keys
        self.dark = False
        # Block 0 as the watch's own firmware left it, the table at 0x0 in it
        self.first_block = None

    def log(self, text):
        line = f'{time.monotonic() - self.began:7.2f} {text}'
        print(line, file=self.console, flush=True)
        if self.setup.args.verbose:
            print(self.name, line, flush=True)

    async def __aenter__(self):
        self.air = phone.Air()
        self.watch = watch.Watch(self.air, {'bridge': self.setup.bridge}, self.chip,
                                 self.programs.values(), self.out, self.log)
        self.watch.asked = lambda number: self.page.job(self.trusted(number))
        self.watch.died = lambda why: self.page.fail(AssertionError(f'the watch is dead: {why}'))
        return self

    async def open(self, which=None, private=False, **more):
        """A page, which stays until the case ends."""
        self.page = await browser.Page(self.air, self.setup.args.webota, private=private,
                                       log=self.log).start()
        await self.page.load(which or self.setup.args.page, **{'model': self.model.key, **more})
        return self.page

    async def __aexit__(self, wrong, *_):
        if self.page:
            self.log(f'the handles of the service: {self.page.handles}')
            await self.page.close()
        await self.watch.close()
        try:
            if not wrong:
                self.never_dead()
        finally:
            if not wrong and not self.setup.args.keep:
                self.chip.remove()
            self.console.close()

    def never_dead(self):
        """
        Whatever the case was: at no time was the watch one that nothing starts again, and block 0,
        whose table the boot loader starts nothing without, is byte for byte what it was.
        """
        expect(not self.watch.deaths, f'the watch was dead: {self.watch.deaths}')
        expect(self.first_block is not None and self.chip.first() == self.first_block,
               'block 0 was written')

    # ---- the flash file

    def simnand(self, *words):
        simnand.main(['simnand', self.chip.path, *map(str, words)])

    def package(self, kind, name, key=None):
        """Setup.package() of a program by its name here."""
        return self.setup.package(kind, self.programs[name], key)

    def vendor(self, jbm='A', program='jbm'):
        """
        A watch whose own firmware has just installed JBM, in the slot that did not run: its tables
        and the other slot, made up as jbm/tests/vendor_watch.py has them, and the real JBM, this
        watch's or another. What that firmware keeps elsewhere is made up too, to be found again.
        """
        self.simnand('new')
        # JBM makes none on a watch, nor here (jbm/boards/mps2_chain.conf)
        self.simnand('table')
        tables = [os.path.join(self.setup.jbm, f'ftab_vendor_{self.model.name}{x}.bin')
                  for x in ('', '_backup')]
        subprocess.run([sys.executable, '-I', boot_chain.VENDOR_WATCH, 'put', boot_chain.SIMNAND,
                        self.chip.path, *tables, '--jbm', jbm, '--model', self.model.name],
                       check=True, stdout=subprocess.DEVNULL)
        self.chip.write(self.chip.slot(jbm)[0], self.programs[program].image)
        some = random.Random(1)
        for name in ('vendor_boot', 'secure', 'upay'):
            self.chip.write(self.setup.layout[name][0], some.randbytes(BLOCK))
        # And where JanusOS will be, none of it erased. Its slot A begins in that firmware's slot B
        for n, name in enumerate(('boot_record', 'device_info', 'code_a', 'code_b', 'sys', 'user')):
            off, size = self.setup.layout[name]
            if name != 'code_a':
                self.chip.write(off, vendor_watch.old_data(2 * n))
            self.chip.write(off + size - BLOCK, vendor_watch.old_data(2 * n + 1))
        # Somewhere past all of Janus's but /user, and a block written in part
        self.chip.write(0x7000000, some.randbytes(5 * PAGE))
        self.chip.retain(0, 0, 0, 0)
        self.first_block = self.chip.first()
        self.keep('ftab', 'vendor_boot', 'secure', 'upay')

    def _backup_runs(self, slot):
        """The backup table's block as the watch's own firmware has it, to run that slot."""
        path = os.path.join(self.setup.jbm, f'ftab_vendor_{self.model.name}_backup.bin')
        with open(path, 'rb') as f:
            table = bytearray(f.read().ljust(BLOCK, b'\xff'))
        struct.pack_into('<I', table, vendor_watch.RUNNING_HCPU,
                         vendor_watch.img_addr(boot_chain.PART[slot]))
        table[vendor_watch.INFO_OFFSET + 4] = RUNNING[slot]
        return bytes(table)

    def given_back(self, before, jbm='A'):
        """
        The watch off: its own firmware is what runs, from the slot that JBM, put into slot jbm, is
        not in. The flash is as it was at that chip.state(), with JBM just put there, but for the
        backup table, which is as it was before that.
        """
        c, slot = self.chip, boot_chain.other(jbm)
        self.unchanged(before, 'the watch went back to its own firmware', but=('ftab_backup',))
        expect(c.loader() == (slot, 'backup') and c.reads(BLOCK, BLOCK),
               f'the boot loader goes by {c.loader()}')
        expect(c.read(c.slot(slot)[0], 64).startswith(vendor_watch.VENDOR),
               f"slot {slot} is not the watch's own firmware")
        # After its last word, the byte of which slot runs, come three that nobody reads: JBM leaves
        # them erased
        last = vendor_watch.INFO_OFFSET + 5
        is_now, was = c.backup(), self._backup_runs(slot)
        expect(is_now[:last] == was[:last] and is_now[last + 3:] == was[last + 3:],
               'the backup table is not what it was before JBM came')
        self.kept()

    def vendor_updates(self, program='jbm'):
        """
        The watch off, its own firmware what runs: an update of that, which is a JBM, goes where
        vendor() has it, into the slot that does not run, and the backup table then runs that.
        """
        c = self.chip
        runs, table = c.loader()
        state = c.backup()[vendor_watch.INFO_OFFSET + 4]
        expect(table == 'backup' and state == RUNNING[runs], f'slot {runs} runs, by {table} {state}')
        to = boot_chain.other(runs)
        c.write(c.slot(to)[0], self.programs[program].image)
        c.write(BLOCK, self._backup_runs(to))
        self.log(f"an update of the watch's own firmware has put {program} into slot {to}")

    async def taken_over(self):
        """
        A watch with JanusOS `janus` in slot A and JBM `jbm`, both good, as first-a leaves it, which
        is run for it once for all cases.
        """
        path = self.setup.taken_over(self.model)
        if not os.path.exists(path):
            self.log('no watch to begin with yet: one is made')
            async with Case(self.setup, f'{self.name}.first', self.model) as c:
                await c.first()
        boot_chain.copy_sparse(path, self.chip.path)
        self.chip.retain(0, 0, 0, 0)
        self.first_block = self.chip.first()
        self.keep('vendor_boot', 'secure', 'upay', 'ftab', 'jbm_a')

    async def first(self, jbm='A', backup=None):
        """The first install, from a watch that has just got JBM in that slot; and it kept."""
        self.vendor(jbm)
        await self.open()
        await self.pick()
        self.watch.on()
        await self.at_menu()
        if backup:
            await backup()
        await self.user('install', 'janus')
        await self.confirmed()
        await self.off()
        self.installed('janus')
        if jbm == 'A':
            self.setup.make(os.path.basename(self.setup.taken_over(self.model)),
                            lambda path: boot_chain.copy_sparse(self.chip.path, path))

    def keep(self, *names):
        """What of the flash is to stay as it is now, whatever is done to the watch."""
        self.fixed = {**(self.fixed or {}), **{n: self.chip.region(n) for n in names}}

    def unchanged(self, before, what, but=()):
        """Nothing written since that chip.state(), but in the parts named."""
        changes = {n: at for n, at in self.chip.changes(before).items() if n not in but}
        expect(not changes, f'{what}, and the flash was written: '
                            f'{ {n: (len(at), at[:4]) for n, at in changes.items()} }')

    def kept(self):
        for name, was in self.fixed.items():
            expect(self.chip.region(name) == was, f'{name} is not what it was')

    # ---- what a user does

    async def facts(self, want, seconds, what):
        return await self.page.until(lambda f: want(f) and f, seconds, what)

    async def at_menu(self, seconds=60):
        """Connected to JBM, which shows its menu."""
        while True:
            f = await self.facts(lambda f: f['conn'] == 'off' or (
                f.get('view') and f['view']['screen'] in (MENU, ERROR) and not f.get('task')),
                seconds, "JBM's menu")
            if f['conn'] != 'off':
                expect(f['view']['screen'] == MENU, f'an error screen: {f["view"]}')
                sealed(f)
                return f
            await self.connect()

    async def at_janus(self, seconds=60):
        """Connected to JanusOS, which has said what it is."""
        while True:
            f = await self.facts(lambda f: not f.get('task') and (
                f['conn'] == 'off' or f['conn'] == 'on' and f.get('version')), seconds, 'JanusOS')
            if f['conn'] != 'off':
                expect(f['program'] == 'janus', f'{f["version"]} in place of JanusOS')
                sealed(f)
                return f
            await self.connect()

    async def connect(self):
        """The button, and the browser's chooser: up, or nothing found."""
        await self.page.press('connect')
        await self.facts(lambda f: f['conn'] != 'connecting', 90, 'the end of a connect')

    async def trusted(self, number):
        """
        The watch asks whether this page may use it, while the page connects: somebody with both in
        view, who allows it if the page has the same number.
        """
        f = await self.facts(lambda f: f.get('number'), 10, 'the page to show a number')
        same = str(f['number']['digits']) == number
        self.log(f'the watch shows {number}, the page {f["number"]["digits"]}')
        if same and self.dark:
            await self.watch.keys('down')
            await self.facts(lambda f: not f.get('number'), 10, 'the keys to let the page in')
            await self.watch.keys('up')
            return
        await self.watch.type('y' if same else 'n')
        expect(same, 'the watch and the page do not show the same number')

    def next(self, goal, name, f):
        """
        What somebody does next who wants the program `name` on the watch, from what the page says:
        a button, 'done', or None to wait.
        """
        want = self.programs[name].version
        if f.get('task'):
            return None
        if f['conn'] == 'off':
            return 'connect'
        # Up, and the watch has said what it is
        if f['conn'] != 'on' or not f.get('version'):
            return None
        sealed(f)
        version = f['version'].rsplit(' ', 1)[-1]
        view = f.get('view')
        if goal == 'install':
            if f['program'] == 'janus':
                return 'done' if version == want else 'update'
            if not view or view.get('checking'):
                return None
            return {MENU: 'install', WAITING: 'install', ERROR: 'reboot'}.get(view['screen'])
        # A JBM's own update
        if f['program'] == 'janus':
            return 'to-jbm'
        if not view or view.get('checking'):
            return None
        if view['screen'] == MENU:
            return 'done' if f['program'] == 'jbm' and version == want else 'self-update'
        return 'reboot' if view['screen'] == ERROR else None

    async def user(self, goal, name, tries=1, seconds=300):
        """
        Somebody at the page until the watch has what they want, pressing what the page lets them.
        An action that writes is begun tries times at most. How often they pressed each.
        """
        pressed = {}
        while True:
            now = await self.page.until(lambda f: self.next(goal, name, f), seconds,
                                        f'something to do for {goal} {name}')
            if now == 'done':
                self.log(f'{goal} {name}: done, pressed {pressed}')
                return pressed
            pressed[now] = pressed.get(now, 0) + 1
            if now == 'connect':
                expect(pressed[now] <= CONNECTS, f'not to be connected to in {CONNECTS} times')
                await self.connect()
                continue
            most = CONNECTS if now in RESTARTS else tries
            expect(pressed[now] <= most, f'{now} did not do in {most} times: '
                                         f'{self.page.facts.get("ended")}')
            ended = await self.press(now, seconds)
            if not ended and now in RESTARTS:
                # Taken, and the watch restarts
                await self.facts(lambda f: f['conn'] != 'on', 10, f'the restart after {now}')

    async def press(self, action, seconds=300):
        """An action's button, and the action to its end, which the page's `ended` tells."""
        if not await self.page.press(action):
            raise AssertionError(f'the page does not let {action} be pressed: '
                                 f'{await self.why(action)}')
        return await self.end(action, seconds)

    async def end(self, action, seconds=300):
        f = await self.facts(lambda f: not f.get('task'), seconds, f'the end of {action}')
        if f.get('ended'):
            self.log(f'{action} ended: {f["ended"]}')
        return f.get('ended')

    async def why(self, action):
        """Why the page does not let it be pressed; the page of tools/webota/ does not say."""
        return None if self.page.loaded['which'] == 'original' else \
            await self.page.call('why', action=action)

    async def pick(self, janus='janus', jbm='jbm-next', kind='install', own=False):
        """The packages for the buttons, a release's; or the JBM's own, a file of the user's."""
        for action in ('install', 'update'):
            await self.page.pick(action, self.package(kind, janus))
        if jbm in self.programs:
            await self.page.pick('self-update', self.package('self-update', jbm), own=own)

    # ---- what goes wrong

    def cut(self, how, point, **more):
        """
        At a message, or at an answer of the watch's, which the page then does not get
        (browser.Messages), the link goes: 'lost' for both ends at once, 'page-late' and
        'watch-late' with one end finding out later than the other; or 'stop' is pressed, the page
        is loaded again ('reload'), or the watch's battery is pulled ('power').
        """
        self.stopped = None
        self.cut_by = self.page.answers if '-rsp' in point else self.page.messages
        self.cut_by.at(point, lambda: getattr(self, f'_{how.replace("-", "_")}')(**more))

    def _lost(self):
        self.log('the link is lost')
        self.page.lose()

    async def _page_late(self, seconds=3):
        self.log('the watch loses the link')
        link = self.page.link
        self.watch.lose(both=False)
        await asyncio.sleep(seconds)
        # The page may have found out by itself, and have another by now
        if link and self.page.link is link:
            self.log('the page too')
            self.page.lose()

    async def _watch_late(self, seconds=3):
        self.log('the page loses the link')
        start = self.watch.starts[-1]
        self.page.lose(both=False)
        await asyncio.sleep(seconds)
        # One that restarted has forgotten it, and may have another by now
        if self.watch.starts[-1] is start:
            self.log('the watch too')
            self.watch.lose(both=False)

    async def _stop(self):
        self.stopped = await self.page.press('stop')

    async def _reload(self):
        await self.page.reload()

    async def _power(self):
        self.log('the power goes')
        await self.watch.off()
        self.alive()
        self.watch.on()

    def jbms(self):
        """The JBMs made for this watch."""
        return [p for p in self.programs.values() if p.own and not p.is_janus]

    def alive(self):
        """The watch off: whatever happened to it, its boot loader finds a whole JBM."""
        c = self.chip
        slot, table = c.loader()
        p = c.program(self.jbms(), c.slot(slot)[0])
        expect(p, f'slot {slot}, which the boot loader starts by the {table} table, '
                  'is no whole JBM')
        self.log(f'the boot loader starts {p.name}, slot {slot}, by the {table} table')
        return p

    # ---- what is to be true of the watch

    def slot_of(self, name):
        """The slot JanusOS or JBM `name` is in and runs from, by the boot record; '' if in none."""
        p = self.programs[name]
        slots = self.chip.slots() if p.is_janus else self.chip.record()
        crc = zlib.crc32(p.image)
        for slot, r in slots.items():
            if r and r['ok'] and (r['len'], r['crc']) == (len(p.image), crc) and r['confirmed']:
                return slot
        return ''

    async def confirmed(self, seconds=60):
        """
        JanusOS up, by its own word: its trial over, if it is on one, and /user its own, if it was
        not yet (services/confirm/confirm.c).
        """
        def up():
            s = self.watch.starts[-1] if self.watch.starts else None
            if not s or not s.program.is_janus:
                return False

            def said(text):
                return self.watch.said(text, s.number)
            return said('svc: ready') and \
                (said('boot: confirmed slot') or not said('boot: on trial')) and \
                (said('boot: /user ready') or not said('/user left alone'))

        await self.until(up, seconds, 'JanusOS up and confirmed')

    async def off(self):
        """The watch off, which the page has seen: what it says of it is no longer to be gone by."""
        await self.watch.off()
        await self.facts(lambda f: f['conn'] != 'on', 10, 'the page to lose the watch')

    async def until(self, cond, seconds, what):
        """Something of the watch, which has to stay on."""
        end = time.monotonic() + seconds
        while not cond():
            expect(time.monotonic() < end, f'{what}: not within {seconds} s')
            expect(self.watch.state == watch.ON, f'{what}: the watch is {self.watch.state}, '
                                                 f'{self.watch.why}')
            await asyncio.sleep(0.05)

    def installed(self, janus, jbm='jbm', sys_of=None):
        """
        The watch off: JanusOS `janus` is whole in a slot, /sys is its build's, or sys_of's,
        and the record says so and that it is good; the backup table reads and starts JBM `jbm`,
        whole and good too, and the table at 0x0 a whole one; and what is not Janus's is as it was.
        """
        c = self.chip
        p, slot = self.programs[janus], self.slot_of(janus)
        expect(slot, f'{janus} is not a JanusOS the record has as good: {c.slots()}')
        off = self.setup.layout[f'code_{slot.lower()}'][0]
        expect(c.program([p], off) is p, f'slot {slot} is not {janus}')
        image = self.programs[sys_of or janus].sys
        expect(c.holds_sys(image), f'/sys is not that of {sys_of or janus}')
        with open(image, 'rb') as f:
            expect(c.slots()[slot]['sys'] == (os.path.getsize(image), zlib.crc32(f.read())),
                   f"the record's /sys is not that of {sys_of or janus}")
        self.boots(jbm)
        self.kept()
        return slot

    def boots(self, jbm='jbm'):
        """The watch off: the boot loader starts JBM `jbm`, which the record has as good."""
        c = self.chip
        running, table = c.loader()
        p = self.programs[jbm]
        expect(c.program([p], c.slot(running)[0]) is p, f'the boot loader does not start {jbm}')
        expect(table == 'backup' and c.taken(), 'the backup table does not read, or is not JBM\'s')
        # The table at 0x0 is the watch's own for good: without the backup it starts slot A's JBM,
        # as much of it as there is, which has to be whole whatever slot runs
        main, backup = c.main(), c.backup()
        expect(vendor_watch.running(main) == boot_chain.PART['A'] and
               c.slot('A', main)[0] == c.jbm_slots['A'][0], 'the table at 0x0 does not run slot A')
        expect(c.whole('A') and c.program(self.jbms(), c.jbm_slots['A'][0]),
               'slot A holds no whole JBM')
        for table, slot in (main, 'A'), (backup, running):
            boots, = struct.unpack_from('<I', table, IMAGES + (boot_chain.PART[slot] - 2) * IMAGE)
            expect(boots >= c.record()[slot]['len'], f'a table boots {boots} bytes of slot {slot}')
        # The same but for JBM's slots and which one runs
        tables = [bytearray(t[:vendor_watch.FTAB_SIZE]) for t in (main, backup)]
        for t in tables:
            struct.pack_into('<I', t, vendor_watch.RUNNING_HCPU, 0)
            for part in boot_chain.PART.values():
                t[4 + 16 * part:4 + 16 * (part + 1)] = bytes(16)
                t[IMAGES + (part - 2) * IMAGE:IMAGES + (part - 1) * IMAGE] = bytes(IMAGE)
        expect(tables[0] == tables[1], 'the backup table differs from 0x0 in more than JBM\'s slots')
        # Slot A's may be the same, once slot B's has put itself there
        r = c.record()[running]
        expect(c.whole(running) and r['confirmed'] and
               (r['len'], r['crc']) == (len(p.image), zlib.crc32(p.image)),
               f'{jbm} in slot {running} is not one the record has as good')
        return running
