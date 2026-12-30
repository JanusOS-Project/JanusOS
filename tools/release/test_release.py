#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 -I tools/release/test_release.py
#
# The release scripts' own tests, in the activated workspace (NOTICE is made of the licenses under
# third_party/), with git, CMake and Node. The version and prepare.py are tried on small
# repositories made for it, with tags of their own; package.py and verify.py on firmware made up
# of a few bytes, signed with a key made for it: once as it is to be, then spoilt in each way
# verify.py is there to stop at; publish.sh on a gh played by a script. Nothing is built, QEMU does
# not run (install.py), and nothing is asked of the network.

import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import build
import install
import keys
import package
import prepare
import release
import verify
from release import ROOT, Stop

GIT = dict(os.environ, GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_SYSTEM=os.devnull,
           GIT_AUTHOR_NAME='A', GIT_AUTHOR_EMAIL='a@example.org',
           GIT_COMMITTER_NAME='A', GIT_COMMITTER_EMAIL='a@example.org')
KCONFIG = 'config %s\n\tstring "Version"\n\tdefault "%s"\n\thelp\n\t  Its number.\n\n' \
          'config OTHER\n\tstring "Other"\n\tdefault "9.9.9"\n'


# What is new in a made-up release (changes.json)
NEW = {'en': ['one', 'two'], 'zh': ['一', '二']}


def append(path):
    with open(path, 'a', encoding='utf-8') as f:
        f.write('# more\n')


class Quiet(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.top = Path(temp.name)
        self.said = []

    def say(self, *text, **_):
        self.said.append(' '.join(map(str, text)))

    def stops(self, pattern, fn, *args, **kw):
        with self.assertRaises(Stop) as e:
            fn(*args, **kw)
        self.assertRegex(str(e.exception), pattern)
        return str(e.exception)


class Tree(Quiet):
    """A repository of what a version is made of, with one commit on main and a remote's main."""

    def setUp(self):
        super().setUp()
        self.git('init', '-q', '-b', 'main')
        for app, option in release.NUMBER_OPTION.items():
            (self.top / app).mkdir()
            self.number(app, '0.0.1')
        (self.top / 'cmake').mkdir()
        shutil.copy(Path(ROOT, 'cmake', 'janus_version.cmake'), self.top / 'cmake')
        (self.top / 'tools' / 'release').mkdir(parents=True)
        self.page('https://example.org/page/')
        self.changes({n: NEW for n in ('0.0.1', '0.0.10')})
        self.commit('first')
        self.git('update-ref', 'refs/remotes/origin/main', 'HEAD')

    def git(self, *args):
        return subprocess.run(['git', '-C', str(self.top), *args], env=GIT, check=True,
                              capture_output=True, text=True).stdout.strip()

    def number(self, app, n):
        (self.top / app / 'Kconfig').write_text(KCONFIG % (release.NUMBER_OPTION[app], n))

    def page(self, address):
        t = release.table()
        t['page'] = address
        (self.top / release.TABLE).write_text(json.dumps(t))

    def changes(self, c):
        (self.top / release.CHANGES).write_text(json.dumps(c))

    def commit(self, text):
        self.git('add', '-A')
        self.git('commit', '-q', '--allow-empty', '-m', text)
        self.hash = self.git('rev-parse', '--short=7', 'HEAD')

    def on_main(self):
        self.git('update-ref', 'refs/remotes/origin/main', 'HEAD')

    def version(self, variant=''):
        return release.version(str(self.top), variant)

    def prepare(self, tag=None):
        return prepare.prepare(str(self.top), tag, say=self.say)


class Version(Tree):
    def test_commit(self):
        self.assertEqual(self.version(), '0.0.1-' + self.hash)
        self.assertEqual(self.version('trace'), '0.0.1-%s+trace' % self.hash)
        append(self.top / 'main' / 'Kconfig')
        self.assertEqual(self.version(), '0.0.1-%s-dirty' % self.hash)
        longest = self.version('trace')
        self.assertEqual(longest, '0.0.1-%s-dirty+trace' % self.hash)
        # What the firmware's readers hold (boot/include/boot/version.h), a longer number too
        text = Path(ROOT, 'boot/include/boot/version.h').read_text()
        limit = int(re.search(r'#define BOOT_VERSION_LEN +(\d+)', text).group(1))
        self.assertLessEqual(len(longest) + len('10.10.10') - len('0.0.1'), limit)

    def test_tag(self):
        self.git('tag', 'v0.0.2')
        self.assertEqual(self.version(), '0.0.1-' + self.hash)
        self.git('tag', 'v0.0.1')
        self.assertEqual(self.version(), '0.0.1')
        self.assertEqual(self.version('debug'), '0.0.1+debug')
        # A file git does not know changes nothing; one it does makes it no release
        (self.top / 'note').write_text('x')
        self.assertEqual(self.version(), '0.0.1')
        self.number('jbm', '0.0.1')
        append(self.top / 'jbm' / 'Kconfig')
        self.assertEqual(self.version(), '0.0.1-%s-dirty' % self.hash)
        self.git('checkout', '-q', 'jbm')
        self.commit('after')
        self.assertEqual(self.version(), '0.0.1-' + self.hash)

    def test_annotated_tag(self):
        self.git('tag', '-a', '-m', 'JanusOS 0.0.1', 'v0.0.1')
        self.assertEqual(self.version(), '0.0.1')

    def test_no_git(self):
        shutil.rmtree(self.top / '.git')
        rev = self.top / '.janus-rev'
        self.assertEqual(self.version(), '0.0.1-nogit')
        for line, want in (('1a2b3c4\n', '0.0.1-1a2b3c4'),
                           ('1a2b3c4-dirty\n', '0.0.1-1a2b3c4-dirty'),
                           ('1a2b3c4 v0.0.1\n', '0.0.1'),
                           ('1a2b3c4 v0.0.2\n', '0.0.1-1a2b3c4'),
                           ('1a2b3c4-dirty v0.0.1\n', '0.0.1-1a2b3c4-dirty')):
            rev.write_text(line)
            self.assertEqual(self.version(), want, line)
        self.assertEqual(self.version('trace'), '0.0.1-1a2b3c4-dirty+trace')

    def test_header(self):
        out = self.top / 'v.h'
        args = ['cmake', '-DVERSION=0.0.1', '-DVARIANT=trace', '-DROOT=%s' % self.top,
                '-DMACRO=A_VERSION', '-DOUT=%s' % out, '-P', 'cmake/janus_version.cmake']
        subprocess.run(args, cwd=self.top, check=True)
        self.assertIn('#define A_VERSION "0.0.1-%s+trace"\n' % self.hash, out.read_text())
        when = out.stat().st_mtime_ns
        subprocess.run(args, cwd=self.top, check=True)
        self.assertEqual(out.stat().st_mtime_ns, when)


class Prepare(Tree):
    def test_release(self):
        self.git('tag', 'v0.0.1')
        self.assertEqual(self.prepare('v0.0.1'), '0.0.1')
        self.assertIn('the last release none', self.said[-1])

    def test_next_release(self):
        self.git('tag', 'v0.0.1')
        self.git('tag', 'v0.0.1-rc1')
        for app in release.NUMBER_OPTION:
            self.number(app, '0.0.10')
        self.commit('next')
        self.on_main()
        self.git('tag', 'v0.0.9')
        self.git('tag', 'v0.0.10')
        self.assertEqual(self.prepare('v0.0.10'), '0.0.10')
        self.assertIn('the last release v0.0.9', self.said[-1])

    def test_rehearsal(self):
        self.assertEqual(self.prepare(), '0.0.1-' + self.hash)
        self.git('checkout', '-q', '-b', 'side')
        self.commit('beside')
        self.assertEqual(self.prepare(), '0.0.1-' + self.hash)
        self.assertRegex(self.said[-2], 'note: .* is not on origin/main')

    def test_nothing_said_of_it(self):
        self.changes({'0.0.2': NEW})
        self.commit('of the next only')
        self.on_main()
        self.git('tag', 'v0.0.1')
        for tag in ('v0.0.1', None):
            self.stops('changes.json does not say what is new in 0.0.1', self.prepare, tag)

    def test_what_is_new_is_not_in_both(self):
        for new, why in (({'en': ['one', 'two'], 'zh': ['一']}, 'has 2 en and 1 zh lines'),
                         ({'en': ['one']}, 'is not one or more lines in each of en and zh'),
                         ({'en': [], 'zh': []}, 'is not one or more lines'),
                         ({'en': 'one', 'zh': '一'}, 'is not one or more lines'),
                         ({'en': ['one'], 'zh': ['']}, 'is not one or more lines'),
                         ({'en': ['a\nb'], 'zh': ['一']}, 'is not one or more lines'),
                         (dict(NEW, de=['eins', 'zwei']), 'is not one or more lines')):
            with self.subTest(new=new):
                self.changes({'0.0.1': new})
                self.commit('changed')
                self.on_main()
                self.stops('what is new in 0.0.1 ' + why, self.prepare)
        (self.top / release.CHANGES).write_text('{')
        self.commit('broken')
        self.on_main()
        self.stops('changes.json does not read', self.prepare)

    def test_no_address_of_the_page(self):
        for address in ('not set yet: https:// and the address', '', 'http://example.org/',
                        'https://', 'https:///page/'):
            with self.subTest(address=address):
                self.page(address)
                self.commit('no address')
                self.on_main()
                self.git('tag', 'v0.0.1')
                self.stops('does not have the address of the install page', self.prepare, 'v0.0.1')
                self.git('tag', '-d', 'v0.0.1')
                self.assertEqual(self.prepare(), '0.0.1-' + self.hash)
                self.assertRegex(self.said[-2], 'note: .* the address of the install page')

    def test_form(self):
        for tag in ('0.0.1', 'v0.1', 'v0.0.1-rc1', 'v0.0.01', 'v0.0.1.0', 'va.b.c'):
            self.stops('not of the form', self.prepare, tag)

    def test_numbers_differ(self):
        self.number('jbm', '0.0.2')
        self.commit('one only')
        self.on_main()
        self.git('tag', 'v0.0.1')
        self.stops('main/Kconfig has 0.0.1 and jbm/Kconfig 0.0.2', self.prepare, 'v0.0.1')

    def test_number_is_not_the_tag(self):
        self.git('tag', 'v0.0.2')
        self.stops('the tag is v0.0.2 and the number', self.prepare, 'v0.0.2')

    def test_lower_than_the_last(self):
        self.git('tag', 'v0.0.1')
        self.git('tag', 'v0.0.12')
        self.stops('0.0.1 is not higher than the last release, v0.0.12', self.prepare, 'v0.0.1')
        self.stops('0.0.1 is not higher than the last release, v0.0.12', self.prepare)

    def test_number_left_as_it_was(self):
        self.git('tag', 'v0.0.1')
        self.commit('after')
        self.stops('0.0.1 is not higher than the last release, v0.0.1', self.prepare)

    def test_dirty(self):
        self.git('tag', 'v0.0.1')
        (self.top / 'note').write_text('x')
        self.stops(r'(?s)differs from its commit.*\?\? note', self.prepare, 'v0.0.1')
        (self.top / 'note').unlink()
        append(self.top / 'main' / 'Kconfig')
        self.stops('(?s)differs from its commit.*M main/Kconfig', self.prepare, 'v0.0.1')

    def test_not_on_main(self):
        self.commit('ahead of the server')
        self.git('tag', 'v0.0.1')
        self.stops('is not on origin/main', self.prepare, 'v0.0.1')

    def test_tag_elsewhere(self):
        self.stops('there is no tag v0.0.1 here', self.prepare, 'v0.0.1')
        self.git('tag', 'v0.0.1')
        self.commit('after')
        self.on_main()
        self.stops('the tag v0.0.1 is on', self.prepare, 'v0.0.1')


class Table(Quiet):
    def setUp(self):
        super().setUp()
        self.t = release.table()

    def test_this_tree(self):
        self.assertRegex(release.number(), r'^\d+\.\d+\.\d+$')
        watches = Path(ROOT, 'tools/webota/src/watches.js').read_text()
        for m in self.t['models']:
            self.assertIn("key: '%s'" % m['name'], watches)
            self.assertIn("name: '%s'" % m['title'], watches)
        # Not set yet, or an address
        self.assertRegex(self.t['page'], r'^(not set yet: .*|https://[^ /]+/[^ ]*)$')
        with open(Path(ROOT, release.CHANGES), encoding='utf-8') as c:
            for number in json.load(c):
                self.assertRegex(number, '^%s$' % release.NUMBER.pattern)
                release.changes(number)
        for f in self.t['firmware']:
            text = ''.join(Path(ROOT, c).read_text() for c in f['conf'])
            option = 'JANUS_VARIANT' if f['app'] == 'main' else 'JBM_VARIANT'
            said = re.findall(r'^CONFIG_%s="(.*)"$' % option, text, re.M)
            # A CMake option that makes a variant names it itself
            self.assertEqual(said, [f['variant']] if f['variant'] and 'cmake' not in f else [])
            self.assertIn(f['name'], verify.NEEDS)
        self.assertEqual([f['name'] for f in self.t['firmware'] if release.for_ram(f)],
                         ['janus-ram'])

    def test_names(self):
        names = [k['file'] for k in release.packages(self.t, '0.0.1')]
        self.assertEqual(sorted(names), [
            'janus-hk10promaxplus-v0.0.1-ram.zip', 'janus-hk10promaxplus-v0.0.1-trace.zip',
            'janus-hk10promaxplus-v0.0.1.zip',
            'jbm-hk10promaxplus-v0.0.1-debug-install.zip',
            'jbm-hk10promaxplus-v0.0.1-debug-update.zip',
            'jbm-hk10promaxplus-v0.0.1-install.zip', 'jbm-hk10promaxplus-v0.0.1-ram.zip',
            'jbm-hk10promaxplus-v0.0.1-update.zip'])

    def test_pick(self):
        self.stops('no model x: there are hk10promaxplus', release.pick, self.t['models'], ['x'],
                   'model')
        self.assertEqual([f['name'] for f in release.pick(self.t['firmware'], ['jbm'], 'x')],
                         ['jbm'])


class Build(Quiet):
    def test_options_of_a_row(self):
        model = {'name': 'm', 'title': 'M', 'board': 'm/soc'}
        plain = ['west', 'build', '-o=-j2', '-d', 'b', '-b', 'm/soc', 'main']
        row = {'name': 'x', 'app': 'main', 'variant': '', 'conf': []}
        self.assertEqual(build.west(model, row, 'b', 2), plain)
        conf = '-DEXTRA_CONF_FILE=%s;%s' % (os.path.join(ROOT, 'a.conf'),
                                            os.path.join(ROOT, 'b.conf'))
        row['conf'] = ['a.conf', 'b.conf']
        self.assertEqual(build.west(model, row, 'b', 2), plain + ['--', conf])
        row['cmake'] = {'JANUS_RAM_IMAGE': 'ON', 'A': '1'}
        self.assertEqual(build.west(model, row, 'b', 2),
                         plain + ['--', conf, '-DA=1', '-DJANUS_RAM_IMAGE=ON'])
        row['conf'] = []
        self.assertEqual(build.west(model, row, 'b', 2),
                         plain + ['--', '-DA=1', '-DJANUS_RAM_IMAGE=ON'])
        # One the tree does not have is no variant: CMake only warns of it
        self.assertEqual(len(build.warnings(
            'CMake Warning:\n  Manually-specified variables were not used by the project:\n\n'
            '    JANUS_RAM_IMAGE\n\n\n-- Build files\n')), 1)

    def test_warnings(self):
        self.assertEqual(build.warnings('[1/2] Building C object a.c.obj\n'
                                        '-- Warnings are errors\n'), [])
        for line in ("a.c:3:5: warning: unused variable 'x' [-Wunused-variable]",
                     'ld: warning: a.o: missing .note.GNU-stack section',
                     'x.dts:12.3-5: Warning (unit_address_vs_reg): /soc: no unit name',
                     'warning: JANUS_X (defined at Kconfig:1) was assigned the value y'):
            self.assertEqual(build.warnings('before\n%s\nafter\n' % line), [line])
        known = ('CMake Warning at zephyr/CMakeLists.txt:1084 (message):\n'
                 '  %s\n\n  Excluding target from build.\n\n\n-- Configuring done\n')
        self.assertEqual(build.warnings(
            known % 'No SOURCES given to Zephyr library: drivers__display'), [])
        self.assertEqual(len(build.warnings(known % 'Something else')), 1)
        self.assertEqual(build.warnings(known % 'Something else', ('Something',)), [])

    def test_partition(self):
        text = ('#define DT_N_NODELABEL_code_a_partition DT_N_S_flash_S_partition_6c0000\n'
                '#define DT_N_S_flash_S_partition_6c0000_REG_IDX_0_VAL_SIZE 3932160 '
                '/* 0x3c0000 */\n')
        self.assertEqual(build.partition_size(text, 'code_a_partition'), 0x3c0000)
        self.stops('no size of sys_partition', build.partition_size, text, 'sys_partition')

    def test_third_party(self):
        t = self.top / 'third_party'
        for r in ('zephyr', 'modules/lib/nanopb'):
            (t / r / '.git').mkdir(parents=True)
            (t / r / 'src').mkdir()
        files = [t / 'zephyr/src/a.c', t / 'modules/lib/nanopb/src/b.c', self.top / 'main/c.c']
        self.assertEqual(build.third_party([{'directory': '/', 'file': str(f)} for f in files]),
                         ['modules/lib/nanopb', 'zephyr'])


class BuildCommit(Tree):
    def test_commit(self):
        when = '2026-12-30T23:30:00 -0200'
        subprocess.run(['git', '-C', str(self.top), 'commit', '-q', '--allow-empty', '-m', 'late'],
                       env=dict(GIT, GIT_COMMITTER_DATE=when, GIT_AUTHOR_DATE='2026-01-01T00:00:00Z'),
                       check=True)
        head, seconds = build.commit(str(self.top))
        self.assertEqual(head, self.git('rev-parse', 'HEAD'))
        # The day in UTC, of the commit and not of its author
        self.assertEqual(release.about('0.0.1', seconds, [])['date'], '2026-12-31')
        shutil.rmtree(self.top / '.git')
        self.assertEqual(build.commit(str(self.top)), ('', 0))


class Keys(Quiet):
    def test_not_the_published(self):
        for name in keys.FILES:
            (self.top / name).write_bytes(b'x')
        env = dict(os.environ, SIFLI02_KEYS=str(self.top))
        r = subprocess.run([sys.executable, '-I', keys.__file__, str(self.top / 'to')], env=env,
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn('is not the file SiFli publishes', r.stderr)


# A watch the page knows and nothing is given out for: a package of one is never taken for
# another's
ANOTHER = {'name': 'hk10promax', 'title': 'HK10 Pro Max', 'board': 'hk10promax/sf32lb525uc6'}


class Packages(Quiet):
    """Made-up firmware for two watches, packaged; each test spoils something before or after."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        k = Path(temp.name)
        (k / 's01.bin').write_bytes(bytes(range(32)))
        (k / 'sig_hash.bin').write_bytes(bytes(32))
        subprocess.run(['node', '-e', "require('fs').writeFileSync(process.argv[1], "
                        "require('crypto').generateKeyPairSync('rsa', {modulusLength: 2048})"
                        ".privateKey.export({type: 'pkcs1', format: 'pem'}))",
                        str(k / 'sig_pri.pem')], check=True)
        old = os.environ.get('SIFLI02_KEYS')
        os.environ['SIFLI02_KEYS'] = str(k)
        cls.addClassCleanup(lambda: os.environ.__setitem__('SIFLI02_KEYS', old) if old
                            else os.environ.pop('SIFLI02_KEYS', None))

    def setUp(self):
        super().setUp()
        self.t = release.table()
        self.t['models'].insert(0, ANOTHER)
        for m in self.t['models']:
            for f in self.t['firmware']:
                self.firmware(m, f)

    def firmware(self, m, f, version='0.0.1', size=5000, more='', name=None, slot=None,
                 without=None, when=1798673400):
        """What build.py would leave, of a program of size bytes and options more, one of those it
        needs left out, and of a commit of the time when, 2026-12-30T23:30:00Z."""
        d = Path(release.firmware_dir(str(self.top), m, f))
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir(parents=True)
        whole = release.with_variant(version, f['variant'])
        program = {'main': 'JanusOS', 'jbm': 'Janus Boot Manager'}[f['app']]
        text = b'%s %s\0' % ((name or program).encode(), whole.encode())
        data = struct.pack('<2I', 0x20001000, 0x10000101) + text + m['name'].encode()
        (d / 'zephyr.bin').write_bytes(data.ljust(size, b'\x5a'))
        slots = {'code': slot or (0x3c0000 if f['app'] == 'main' else 0x200000)}
        if f['app'] == 'main':
            (d / 'sys.img').write_bytes(b'/sys'.ljust(2048, b'\0') + b'\xff' * 6144)
            slots['sys'] = 8192
        for n in ('zephyr.elf', 'zephyr.map'):
            (d / n).write_text('%s of %s for %s' % (n, f['name'], m['name']))
        option = 'JANUS_VARIANT' if f['app'] == 'main' else 'JBM_VARIANT'
        needs = dict(verify.NEEDS[f['name']], BOARD_TARGET='"%s"' % m['board'])
        needs[option] = '"%s"' % f['variant']
        needs.pop(without, None)
        (d / 'config').write_text('# CONFIG_SHELL is not set\nCONFIG_JANUS_TEST_CODE_PAD=0\n'
                                  'CONFIG_NAND_TEST_FAIL_ERASES=""\nCONFIG_LV_USE_TLSF=y\n' +
                                  ''.join('CONFIG_%s=%s\n' % o for o in needs.items()) + more)
        b = {'model': m['name'], 'board': m['board'], 'firmware': f['name'], 'version': whole,
             'commit': '', 'time': when, 'slots': slots, 'third_party': ['zephyr'],
             'sha256': {p.name: release.sha256(p) for p in sorted(d.iterdir())}}
        (d / 'build.json').write_text(json.dumps(b))
        return d

    def row(self, firmware, model=0):
        return (self.t['models'][model],
                next(f for f in self.t['firmware'] if f['name'] == firmware))

    def make(self, version='0.0.1'):
        return package.make(str(self.top), version, self.t, say=self.say)

    def verify(self):
        return verify.verify(str(self.top), '0.0.1', self.t, say=self.say)

    def sum_again(self):
        package.write_sums(str(self.top / 'dist'))

    def test_as_it_is_to_be(self):
        self.assertEqual(self.make(), '0.0.1')
        dist = self.top / 'dist'
        self.assertEqual(len(list(dist.iterdir())), 16 + 4)
        installs = self.verify()
        self.assertEqual([os.path.basename(p) for p, _ in installs],
                         ['janus-hk10promax-v0.0.1.zip', 'janus-hk10promax-v0.0.1-trace.zip',
                          'janus-hk10promaxplus-v0.0.1.zip',
                          'janus-hk10promaxplus-v0.0.1-trace.zip'])
        subprocess.run(['sha256sum', '--check', '--quiet', 'SHA256SUMS'], cwd=dist, check=True)
        notes = (self.top / 'notes.md').read_text()
        new = release.changes('0.0.1')
        for n in ('jbm-hk10promaxplus-v0.0.1-install.zip', 'symbols-v0.0.1.tar.xz',
                  self.t['page'], *new['en'], *new['zh'], 'they write nothing'):
            self.assertIn(n, notes)
        self.assertLess(notes.index(new['en'][-1]), notes.index(new['zh'][0]))
        self.assertNotIn('tools/webota', notes)
        first = (dist / 'SHA256SUMS').read_text()
        self.make()
        self.assertEqual((dist / 'SHA256SUMS').read_text(), first)

    def test_about(self):
        self.make()
        path = self.top / 'dist' / release.ABOUT
        self.assertEqual(json.loads(path.read_text()), {
            'format': 1, 'version': '0.0.1', 'date': '2026-12-30',
            'watches': ['hk10promax', 'hk10promaxplus'], 'changes': release.changes('0.0.1')})
        self.assertIn('  release.json\n', (self.top / 'dist' / 'SHA256SUMS').read_text())
        about = json.loads(path.read_text())
        for key, value in (('version', '0.0.2'), ('date', '2026-12-31'), ('format', 2),
                           ('watches', ['hk10promaxplus']), ('watches', None),
                           ('changes', {'en': ['one'], 'zh': ['一']}), ('more', 1)):
            with self.subTest(key=key, value=value):
                path.write_text(json.dumps(dict(about, **{key: value})))
                self.sum_again()
                self.stops('release.json: its %s is ' % key, self.verify)
        path.write_text('{')
        self.sum_again()
        self.stops('release.json does not read', self.verify)
        path.unlink()
        self.stops('release.json is missing', self.verify)

    def test_about_a_rehearsal(self):
        for m in self.t['models']:
            for f in self.t['firmware']:
                self.firmware(m, f, version='0.0.1-1a2b3c4')
        self.make('0.0.1-1a2b3c4')
        verify.verify(str(self.top), '0.0.1-1a2b3c4', self.t, say=self.say)
        about = json.loads((self.top / 'dist' / release.ABOUT).read_text())
        self.assertEqual((about['version'], about['changes']),
                         ('0.0.1-1a2b3c4', release.changes('0.0.1')))

    def test_watch_without_a_package_the_page_takes(self):
        t = dict(self.t, firmware=[f for f in self.t['firmware'] if f['name'] != 'janus'])
        self.assertEqual(package.watches(t), [])
        self.assertEqual(package.watches(self.t), ['hk10promax', 'hk10promaxplus'])

    def test_no_commit_no_date(self):
        for m in self.t['models']:
            for f in self.t['firmware']:
                self.firmware(m, f, when=0)
        self.stops('does not know its commit', self.make)

    def test_symbols(self):
        self.make()
        with tarfile.open(self.top / 'dist/symbols-v0.0.1.tar.xz') as t:
            self.assertEqual(len(t.getnames()), 10 * 4)
            f = t.extractfile('symbols-v0.0.1/hk10promaxplus/jbm-debug/zephyr.elf')
            self.assertEqual(f.read(), b'zephyr.elf of jbm-debug for hk10promaxplus')

    def test_versions_differ(self):
        self.firmware(*self.row('jbm', 1), version='0.0.1-1a2b3c4')
        self.stops('more than one version', self.make)

    def test_not_the_version_asked_for(self):
        self.stops('the firmware is 0.0.1, not 0.0.2', self.make, '0.0.2')

    def test_firmware_changed_after_the_build(self):
        d = self.firmware(*self.row('janus'))
        append(d / 'zephyr.bin')
        self.stops('not the file that was built', self.make)

    def test_package_changed_after_the_sums(self):
        self.make()
        p = self.top / 'dist' / 'janus-hk10promax-v0.0.1.zip'
        data = bytearray(p.read_bytes())
        data[2000] ^= 1
        p.write_bytes(data)
        why = self.stops('janus-hk10promax-v0.0.1.zip is not the file SHA256SUMS has the sum of',
                         self.verify)
        self.assertIn('its zephyr.bin is not the one built', why)

    def test_files(self):
        self.make()
        (self.top / 'dist' / 'more.zip').write_text('x')
        self.stops('more.zip is none of the release\'s files', self.verify)
        (self.top / 'dist' / 'more.zip').unlink()
        (self.top / 'dist' / 'NOTICE').unlink()
        self.stops('NOTICE is missing', self.verify)

    def swap(self, a, b):
        shutil.copy(self.top / 'dist' / a, self.top / 'dist' / b)
        self.sum_again()

    def test_another_watch_s(self):
        self.make()
        self.swap('janus-hk10promaxplus-v0.0.1.zip', 'janus-hk10promax-v0.0.1.zip')
        self.stops('its model reads as hk10promaxplus, not hk10promax', self.verify)

    def test_another_kind(self):
        self.make()
        self.swap('jbm-hk10promax-v0.0.1-install.zip', 'jbm-hk10promax-v0.0.1-update.zip')
        self.stops('its kind reads as stock, not jbm', self.verify)

    def test_another_variant(self):
        self.make()
        self.swap('jbm-hk10promax-v0.0.1-debug-update.zip', 'jbm-hk10promax-v0.0.1-update.zip')
        self.stops('its version reads as 0.0.1.debug, not 0.0.1', self.verify)

    def test_what_is_for_ram(self):
        for had, name, why in (
                ('janus-hk10promax-v0.0.1.zip', 'janus-hk10promax-v0.0.1-ram.zip',
                 'its kind reads as janus, not ram'),
                ('janus-hk10promax-v0.0.1-ram.zip', 'janus-hk10promax-v0.0.1.zip',
                 'its kind reads as ram, not janus'),
                ('janus-hk10promaxplus-v0.0.1-ram.zip', 'janus-hk10promax-v0.0.1-ram.zip',
                 'its model reads as hk10promaxplus, not hk10promax'),
                ('jbm-hk10promax-v0.0.1-update.zip', 'jbm-hk10promax-v0.0.1-ram.zip',
                 'its kind reads as jbm, not ram'),
                ('janus-hk10promax-v0.0.1-ram.zip', 'jbm-hk10promax-v0.0.1-ram.zip',
                 'its program reads as janus, not jbm')):
            with self.subTest(had=had, name=name):
                self.make()
                self.swap(had, name)
                self.stops('%s: %s' % (re.escape(name), why), self.verify)

    def test_installed_program_as_the_one_for_ram(self):
        # The right kind and model, of a program that may write the flash
        m, f = self.row('janus')
        d = Path(release.firmware_dir(str(self.top), m, f))
        self.make()
        to = self.top / 'dist' / 'janus-hk10promax-v0.0.1-ram.zip'
        subprocess.run(['node', package.MKPKG, '--ram', str(d / 'zephyr.bin'),
                        '--model', m['name'], '-o', str(to)], check=True, capture_output=True)
        self.sum_again()
        why = self.stops('its version reads as 0.0.1, not 0.0.1.ram', self.verify)
        self.assertIn('its zephyr.bin is not the one built', why)

    def test_does_not_fit(self):
        self.firmware(*self.row('jbm'), size=9000, slot=8192)
        self.make()
        self.stops('its zephyr.bin of 9000 bytes does not fit its partition of 8192', self.verify)

    def test_not_for_the_watch(self):
        for firmware in ('janus', 'janus-ram'):
            with self.subTest(firmware=firmware):
                m, f = self.row(firmware)
                d = self.firmware(m, f)
                data = (d / 'zephyr.bin').read_bytes()
                (d / 'zephyr.bin').write_bytes(struct.pack('<2I', 0x20001000, 0x101) + data[8:])
                b = json.loads((d / 'build.json').read_text())
                b['sha256']['zephyr.bin'] = release.sha256(d / 'zephyr.bin')
                (d / 'build.json').write_text(json.dumps(b))
                self.make()
                self.stops('not linked for the watch', self.verify)
                self.firmware(m, f)

    def test_options(self):
        for firmware, option in (('janus', 'SHELL=y'), ('jbm', 'JANUS_SHELL=y'),
                                 ('janus-trace', 'SHELL=y'), ('jbm-debug', 'JANUS_SHELL=y'),
                                 ('janus', 'JANUS_BENCH_SUPPLY=y'),
                                 ('jbm-debug', 'JANUS_BENCH_SUPPLY=y'),
                                 ('jbm', 'JBM_TEST_NO_POWER_OFF=y'),
                                 ('jbm-debug', 'JBM_TEST_STALL=y'),
                                 ('janus', 'JANUS_TEST_FAULT_MS=1000'),
                                 ('janus-trace', 'ZTEST=y'), ('janus', 'JANUS_USAGE=y'),
                                 ('janus', 'JANUS_POWER_TRACE=y'),
                                 ('janus-trace', 'JANUS_GUI_PROFILE=y'),
                                 ('jbm', 'THREAD_ANALYZER=y'),
                                 ('janus', 'JANUS_LINK_TEST_KEY="00ff"'),
                                 ('jbm', 'JANUS_LINK_TEST_KEY="00ff"'),
                                 ('janus-trace', 'JANUS_LINK_TEST_ANSWER=y'),
                                 ('jbm-debug', 'JANUS_LINK_TEST_ANSWER=y'),
                                 ('jbm', 'FLASH_NAND_BBM_MAKE_TABLE=y'),
                                 ('jbm-debug', 'FLASH_NAND_BBM_MAKE_TABLE=y'),
                                 ('janus-ram', 'FLASH_NAND_BBM_MAKE_TABLE=y'),
                                 ('janus-ram', 'SHELL=y'), ('janus-ram', 'JANUS_BENCH_SUPPLY=y'),
                                 ('janus-ram', 'JANUS_LINK_TEST_ANSWER=y'),
                                 ('janus', 'JANUS_RAM_IMAGE=y'),
                                 ('janus-trace', 'JANUS_RAM_IMAGE=y'),
                                 ('jbm', 'JANUS_RAM_IMAGE=y'), ('jbm-debug', 'JANUS_RAM_IMAGE=y'),
                                 ('jbm', 'TEST_RANDOM_GENERATOR=y')):
            with self.subTest(firmware=firmware, option=option):
                m, f = self.row(firmware)
                self.firmware(m, f, more='CONFIG_%s\n' % option)
                self.make()
                self.stops('%s for hk10promax: CONFIG_%s' % (firmware, option), self.verify)
                self.firmware(m, f)

    def test_every_jbm_loads_into_ram(self):
        for firmware in ('jbm', 'jbm-debug'):
            with self.subTest(firmware=firmware):
                m, f = self.row(firmware)
                self.firmware(m, f, without='JBM_RAM_LOAD')
                self.make()
                self.stops('%s for hk10promax: CONFIG_JBM_RAM_LOAD is not set, not y' % firmware,
                           self.verify)
                self.firmware(m, f)

    def test_not_made_for_ram(self):
        self.firmware(*self.row('janus-ram'), without='JANUS_RAM_IMAGE')
        self.make()
        self.stops('janus-ram for hk10promax: CONFIG_JANUS_RAM_IMAGE is not set, not y',
                   self.verify)

    def test_not_the_variant_it_says(self):
        m, f = self.row('janus-trace')
        d = self.firmware(m, f)
        text = (d / 'config').read_text().replace('CONFIG_JANUS_USAGE=y\n', '')
        self.assertEqual(verify.rules(f, m['board'], verify.config(text)),
                         ['CONFIG_JANUS_USAGE is not set, not y'])
        self.assertEqual(verify.rules(f, 'another/board', verify.config(
            (d / 'config').read_text())), ['CONFIG_BOARD_TARGET is "%s", not "another/board"'
                                           % m['board']])


# What publish.sh asks of gh, played on a directory: state is "true" for a draft, up/ its files
GH = '''#!/usr/bin/env bash
echo "$1 $2 $3" >> "$FAKE/log"
case "$1 $2" in
"release view")
	[[ -e $FAKE/state ]] || exit 1
	case $* in
	*isDraft*) cat "$FAKE/state" ;;
	*assets*) for f in "$FAKE"/up/*; do
		echo "sha256:$(sha256sum < "$f" | cut -d' ' -f1)  $(basename "$f")"
	done ;;
	*) echo https://example.org/release ;;
	esac ;;
"release create")
	mkdir "$FAKE/up"
	for f in "$@"; do [[ ! -f $f || $f == *notes.md ]] || cp "$f" "$FAKE/up"; done
	[[ ! -e $FAKE/spoil ]] || echo x >> "$FAKE/up/NOTICE"
	echo true > "$FAKE/state" ;;
"release delete") rm -r "$FAKE/up" "$FAKE/state" ;;
"release edit") [[ $* == *--draft=false* ]] && echo false > "$FAKE/state" ;;
esac
'''


class Publish(Quiet):
    def setUp(self):
        super().setUp()
        dist = self.top / 'r' / 'dist'
        dist.mkdir(parents=True)
        for n in ('NOTICE', 'janus-hk10promaxplus-v0.0.1.zip'):
            (dist / n).write_text(n)
        package.write_sums(str(dist))
        (self.top / 'r' / 'notes.md').write_text('Take the files of your watch.')
        self.fake = self.top / 'fake'
        self.fake.mkdir()
        (self.fake / 'gh').write_text(GH)
        (self.fake / 'gh').chmod(0o755)

    def publish(self, *args):
        env = dict(os.environ, FAKE=str(self.fake),
                   PATH='%s:%s' % (self.fake, os.environ['PATH']))
        return subprocess.run([os.path.join(release.HERE, 'publish.sh'), *args,
                               str(self.top / 'r')], env=env, capture_output=True, text=True)

    def calls(self):
        log = self.fake / 'log'
        return log.read_text().split('\n')[:-1] if log.exists() else []

    def state(self):
        return (self.fake / 'state').read_text().strip()

    def test_list(self):
        r = self.publish('--list', 'v0.0.1')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('would have 3 files', r.stdout)
        self.assertIn('janus-hk10promaxplus-v0.0.1.zip', r.stdout)
        self.assertEqual(self.calls(), [])

    def test_public_at_the_end(self):
        r = self.publish('v0.0.1')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.state(), 'false')
        self.assertEqual(self.calls()[1], 'release create v0.0.1')
        self.assertEqual(self.calls()[-2], 'release edit v0.0.1')
        self.assertEqual(len(list((self.fake / 'up').iterdir())), 3)

    def test_draft_left_over(self):
        (self.fake / 'state').write_text('true')
        (self.fake / 'up').mkdir()
        self.assertEqual(self.publish('v0.0.1').returncode, 0)
        self.assertIn('release delete v0.0.1', self.calls())
        self.assertEqual(self.state(), 'false')

    def test_public_already(self):
        (self.fake / 'state').write_text('false')
        r = self.publish('v0.0.1')
        self.assertEqual(r.returncode, 1)
        self.assertIn('is public already', r.stdout)
        self.assertEqual(self.calls(), ['release view v0.0.1'])

    def test_not_up_whole(self):
        (self.fake / 'spoil').write_text('')
        r = self.publish('v0.0.1')
        self.assertEqual(r.returncode, 1)
        self.assertIn('stays a draft', r.stdout)
        self.assertEqual(self.state(), 'true')

    def test_changed_since(self):
        (self.top / 'r' / 'dist' / 'NOTICE').write_text('another')
        self.assertEqual(self.publish('v0.0.1').returncode, 1)
        self.assertEqual(self.calls(), [])


class Notice(Quiet):
    def setUp(self):
        super().setUp()
        self.notices = json.loads(Path(package.NOTICES).read_text())

    def test_each_part(self):
        text = package.notice('0.0.1', 'abc', ['zephyr', 'modules/lib/gui/lvgl'], self.notices)
        for n in self.notices:
            self.assertIn(n['name'], text)
        for words in ('GNU GENERAL PUBLIC LICENSE', 'SIL OPEN FONT LICENSE', 'Mozilla Public',
                      'Apache License', 'UNICODE LICENSE', 'their repository at commit abc'):
            self.assertIn(words, text)
        # Each text once
        self.assertEqual(text.count('SIL OPEN FONT LICENSE Version 1.1 - 26'), 2)

    def test_none_left_out(self):
        self.stops('says nothing of modules/lib/new',
                   package.notice, '0.0.1', 'abc', ['zephyr', 'modules/lib/new'], self.notices)
        fonts = {str(p.parent.relative_to(ROOT)) for p in Path(ROOT, 'assets').rglob('*.ttf')}
        self.assertEqual(fonts, {n['assets'] for n in self.notices if 'assets' in n})


class Install(Quiet):
    def test_regions(self):
        text = ('[00:00:00.010] <inf> jbm: region code-a: 0x3c0000 bytes at 0x6c0000\n'
                '[00:00:00.010] <inf> jbm: region sys: 0x2000000 bytes at 0xe80000\n')
        self.assertEqual(install.regions(text), {'code-a': (0x6c0000, 0x3c0000),
                                                 'sys': (0xe80000, 0x2000000)})


if __name__ == '__main__':
    unittest.main()
