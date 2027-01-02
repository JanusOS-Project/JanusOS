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
# verify.py is there to stop at; publish.sh on a gh played by a script. Of the trials with released
# programs it is which there are and what is put together (partner.py, install.py). Which page is
# out is asked of a server of its own (deployed.py), and a library like that page's made of the
# browser tools'. Nothing is built, QEMU does not run, and nothing is asked of the network.

import contextlib
import fnmatch
import http.server
import io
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
import threading
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import build
import deployed
import install
import keys
import package
import partner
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
    """A repository of what a version is made of, with the joint release's commit behind the one
    that is on main, and a remote's main."""

    def setUp(self):
        super().setUp()
        self.git('init', '-q', '-b', 'main')
        for program in release.PROGRAMS:
            (self.top / release.kconfig(program)).parent.mkdir()
            self.number(program, '0.0.1')
        (self.top / 'cmake').mkdir()
        shutil.copy(Path(ROOT, 'cmake', 'janus_version.cmake'), self.top / 'cmake')
        (self.top / 'tools' / 'release').mkdir(parents=True)
        self.table(page='https://example.org/page/', needs={'jbm': '0.0.1'})
        self.changes({p: {n: NEW for n in ('0.0.1', '0.0.2', '0.0.10')} for p in release.PROGRAMS})
        self.commit('first')
        self.git('tag', 'v0.0.1')
        for program in release.PROGRAMS:
            self.number(program, '0.0.2')
        self.commit('next')
        self.on_main()

    def git(self, *args):
        return subprocess.run(['git', '-C', str(self.top), *args], env=GIT, check=True,
                              capture_output=True, text=True).stdout.strip()

    def number(self, program, n):
        (self.top / release.kconfig(program)).write_text(
            KCONFIG % (release.PROGRAMS[program]['option'], n))

    def table(self, **changed):
        path = self.top / release.TABLE
        t = json.loads(path.read_text()) if path.exists() else release.table()
        path.write_text(json.dumps(dict(t, **changed)))

    def changes(self, c):
        (self.top / release.CHANGES).write_text(json.dumps(c))

    def commit(self, text):
        self.git('add', '-A')
        self.git('commit', '-q', '--allow-empty', '-m', text)
        self.hash = self.git('rev-parse', '--short=7', 'HEAD')

    def on_main(self):
        self.git('update-ref', 'refs/remotes/origin/main', 'HEAD')

    def version(self, program, variant=''):
        return release.version(program, str(self.top), variant)

    def versions(self):
        """JBM's and JanusOS's."""
        return tuple(self.version(p) for p in release.PROGRAMS)

    def prepare(self, tag=None, program=None):
        return prepare.prepare(str(self.top), program or release.release_of(tag)[0], tag,
                               say=self.say)


class Version(Tree):
    def test_commit(self):
        build = '0.0.2-' + self.hash
        self.assertEqual(self.versions(), (build, build))
        self.assertEqual(self.version('janusos', 'trace'), build + '+trace')
        append(self.top / 'main' / 'Kconfig')
        self.assertEqual(self.versions(), (build + '-dirty', build + '-dirty'))
        longest = self.version('janusos', 'trace')
        self.assertEqual(longest, build + '-dirty+trace')
        # What the firmware's readers hold (boot/include/boot/version.h), a longer number too
        text = Path(ROOT, 'boot/include/boot/version.h').read_text()
        limit = int(re.search(r'#define BOOT_VERSION_LEN +(\d+)', text).group(1))
        self.assertLessEqual(len(longest) + len('10.10.10') - len('0.0.2'), limit)

    def test_own_tag_alone(self):
        build = '0.0.2-' + self.hash
        self.git('tag', 'jbm-v0.0.2')
        self.assertEqual(self.versions(), ('0.0.2', build))
        self.assertEqual(self.version('jbm', 'debug'), '0.0.2+debug')
        self.assertEqual(self.version('janusos', 'trace'), build + '+trace')
        self.git('tag', '-d', 'jbm-v0.0.2')
        self.git('tag', 'janusos-v0.0.2')
        self.assertEqual(self.versions(), (build, '0.0.2'))
        self.git('tag', 'jbm-v0.0.2')
        self.assertEqual(self.versions(), ('0.0.2', '0.0.2'))

    def test_own_tag_of_another_number(self):
        self.number('jbm', '0.0.3')
        self.commit('ahead')
        for tag in ('jbm-v0.0.2', 'janusos-v0.0.3', 'jbm-v0.0.31', 'xjbm-v0.0.3'):
            self.git('tag', tag)
        self.assertEqual(self.versions(), ('0.0.3-' + self.hash, '0.0.2-' + self.hash))

    def test_joint_tag(self):
        # No program's own, whatever number it has
        for tag in ('v0.0.2', 'jbm-0.0.2', 'janus-v0.0.2'):
            self.git('tag', tag)
        self.assertEqual(self.versions(), ('0.0.2-' + self.hash,) * 2)

    def test_changed(self):
        self.git('tag', 'jbm-v0.0.2')
        self.git('tag', 'janusos-v0.0.2')
        # A file git does not know changes nothing; one it does makes it no release, the other
        # program's too
        (self.top / 'note').write_text('x')
        self.assertEqual(self.versions(), ('0.0.2', '0.0.2'))
        append(self.top / 'jbm' / 'Kconfig')
        self.assertEqual(self.versions(), ('0.0.2-%s-dirty' % self.hash,) * 2)
        self.git('checkout', '-q', 'jbm')
        self.commit('after')
        self.assertEqual(self.versions(), ('0.0.2-' + self.hash,) * 2)

    def test_annotated_tag(self):
        self.git('tag', '-a', '-m', 'JanusOS 0.0.2', 'janusos-v0.0.2')
        self.assertEqual(self.versions(), ('0.0.2-' + self.hash, '0.0.2'))

    def test_no_git(self):
        shutil.rmtree(self.top / '.git')
        rev = self.top / '.janus-rev'
        self.assertEqual(self.versions(), ('0.0.2-nogit', '0.0.2-nogit'))
        build, dirty = '0.0.2-1a2b3c4', '0.0.2-1a2b3c4-dirty'
        for line, jbm, janusos in (
                ('', '0.0.2-nogit', '0.0.2-nogit'), ('1a2b3c4', build, build),
                ('1a2b3c4-dirty', dirty, dirty),
                ('1a2b3c4 jbm-v0.0.2', '0.0.2', build), ('1a2b3c4 janusos-v0.0.2', build, '0.0.2'),
                ('1a2b3c4 jbm-v0.0.2 janusos-v0.0.2', '0.0.2', '0.0.2'),
                ('1a2b3c4  janusos-v0.0.2 jbm-v0.0.2 ', '0.0.2', '0.0.2'),
                ('1a2b3c4 v0.0.1 jbm-v0.0.2', '0.0.2', build),
                ('1a2b3c4 v0.0.2', build, build),
                ('1a2b3c4 jbm-v0.0.3 janusos-v0.0.20', build, build),
                ('1a2b3c4-dirty jbm-v0.0.2 janusos-v0.0.2', dirty, dirty)):
            with self.subTest(line=line):
                rev.write_text(line + '\n')
                self.assertEqual(self.versions(), (jbm, janusos))
        self.assertEqual(self.version('janusos', 'trace'), dirty + '+trace')

    def test_header(self):
        out = self.top / 'v.h'
        args = ['cmake', '-DPROGRAM=janusos', '-DVERSION=0.0.2', '-DVARIANT=trace',
                '-DROOT=%s' % self.top, '-DMACRO=A_VERSION', '-DOUT=%s' % out, '-P',
                'cmake/janus_version.cmake']
        subprocess.run(args, cwd=self.top, check=True)
        self.assertIn('#define A_VERSION "0.0.2-%s+trace"\n' % self.hash, out.read_text())
        when = out.stat().st_mtime_ns
        subprocess.run(args, cwd=self.top, check=True)
        self.assertEqual(out.stat().st_mtime_ns, when)

    def test_whose(self):
        for program, why in ((['-DPROGRAM=janus'], "is jbm or janusos, not 'janus'"),
                             ([], 'PROGRAM not given')):
            r = subprocess.run(['cmake', *program, '-DVERSION=0.0.2', '-DROOT=%s' % self.top, '-P',
                                'cmake/janus_version.cmake'], cwd=self.top, capture_output=True,
                               text=True)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn(why, r.stderr)


class Prepare(Tree):
    def test_release(self):
        for tag in ('jbm-v0.0.2', 'janusos-v0.0.2'):
            self.git('tag', tag)
            self.assertEqual(self.prepare(tag), '0.0.2')
            self.assertIn('release %s: version 0.0.2' % tag, self.said[-1])
            self.assertIn('the last release v0.0.1', self.said[-1])

    def test_other_number_is_any(self):
        self.git('tag', 'janusos-v0.0.9')
        # The last release's own, a lower one and a higher one
        for other in ('0.0.9', '0.0.1', '1.0.0'):
            with self.subTest(other=other):
                self.number('janusos', other)
                self.commit('JanusOS is at ' + other)
                self.on_main()
                self.git('tag', '-f', 'jbm-v0.0.2')
                self.assertEqual(self.prepare('jbm-v0.0.2'), '0.0.2')

    def test_next_release(self):
        self.git('tag', 'jbm-v0.0.2')
        self.git('tag', 'janusos-v0.0.30')
        self.git('tag', 'jbm-v0.0.11-rc1')
        # Neither form releases anything
        self.git('tag', 'v0.0.11')
        self.git('tag', 'jbm-0.0.11')
        self.number('jbm', '0.0.10')
        self.commit('next')
        self.on_main()
        self.git('tag', 'jbm-v0.0.9')
        self.git('tag', 'jbm-v0.0.10')
        self.assertEqual(self.prepare('jbm-v0.0.10'), '0.0.10')
        self.assertIn('the last release jbm-v0.0.9', self.said[-1])

    def test_rehearsal(self):
        for program in release.PROGRAMS:
            self.assertEqual(self.prepare(program=program), '0.0.2-' + self.hash)
        self.git('checkout', '-q', '-b', 'side')
        self.commit('beside')
        self.assertEqual(self.prepare(program='jbm'), '0.0.2-' + self.hash)
        self.assertRegex(self.said[-2], 'note: .* is not on origin/main')

    def test_nothing_said_of_it(self):
        self.changes({'jbm': {'0.0.3': NEW}, 'janusos': {'0.0.2': NEW}})
        self.commit('of the next only')
        self.on_main()
        self.git('tag', 'jbm-v0.0.2')
        for tag in ('jbm-v0.0.2', None):
            self.stops('changes.json does not say what is new in jbm 0.0.2', self.prepare, tag,
                       'jbm')
        self.changes({'0.0.2': NEW})
        self.stops('changes.json does not say what is new in janusos 0.0.2', self.prepare,
                   program='janusos')

    def test_what_is_new_is_not_in_both(self):
        for new, why in (({'en': ['one', 'two'], 'zh': ['一']}, 'has 2 en and 1 zh lines'),
                         ({'en': ['one']}, 'is not one or more lines in each of en and zh'),
                         ({'en': [], 'zh': []}, 'is not one or more lines'),
                         ({'en': 'one', 'zh': '一'}, 'is not one or more lines'),
                         ({'en': ['one'], 'zh': ['']}, 'is not one or more lines'),
                         ({'en': ['a\nb'], 'zh': ['一']}, 'is not one or more lines'),
                         (dict(NEW, de=['eins', 'zwei']), 'is not one or more lines')):
            with self.subTest(new=new):
                self.changes({'jbm': {'0.0.2': new}, 'janusos': {'0.0.2': NEW}})
                self.commit('changed')
                self.on_main()
                self.stops('what is new in jbm 0.0.2 ' + why, self.prepare, program='jbm')
                self.prepare(program='janusos')
        for text in ('{', '[]', '{"jbm": []}'):
            (self.top / release.CHANGES).write_text(text)
            self.commit('broken')
            self.on_main()
            self.stops('changes.json does not read', self.prepare, program='jbm')

    def test_no_address_of_the_page(self):
        for address in ('not set yet: https:// and the address', '', 'http://example.org/',
                        'https://', 'https:///page/'):
            with self.subTest(address=address):
                self.table(page=address)
                self.commit('no address')
                self.on_main()
                self.git('tag', 'jbm-v0.0.2')
                self.stops('does not have the address of the install page', self.prepare,
                           'jbm-v0.0.2')
                self.git('tag', '-d', 'jbm-v0.0.2')
                self.assertEqual(self.prepare(program='jbm'), '0.0.2-' + self.hash)
                self.assertRegex(self.said[-2], 'note: .* the address of the install page')

    def needs(self, jbm):
        self.table(needs=jbm)
        self.commit('needs another')
        self.on_main()
        self.git('tag', '-f', 'janusos-v0.0.2')

    def test_needs_a_released_jbm(self):
        self.needs({'jbm': '0.0.0'})
        for tag in ('janusos-v0.0.2', None):
            self.stops('JanusOS needs JBM 0.0.0, which has no release', self.prepare, tag,
                       'janusos')
        # JanusOS's own releases are none of JBM's
        self.git('tag', 'janusos-v0.0.0')
        self.stops('there is no tag jbm-v0.0.0', self.prepare, 'janusos-v0.0.2')
        self.git('tag', 'jbm-v0.0.0')
        self.assertEqual(self.prepare('janusos-v0.0.2'), '0.0.2')

    def test_needs_the_jbm_of_this_tree(self):
        self.needs({'jbm': '0.0.2'})
        self.stops('JanusOS needs JBM 0.0.2, which has no release', self.prepare, 'janusos-v0.0.2')
        self.git('tag', '-d', 'janusos-v0.0.2')
        # To be released first: a rehearsal of either may be before it
        for program in release.PROGRAMS:
            self.assertEqual(self.prepare(program=program), '0.0.2-' + self.hash)
            self.assertRegex(self.said[-2], 'note: .* needs JBM 0.0.2, which has no release')
        self.git('tag', 'jbm-v0.0.2')
        self.git('tag', 'janusos-v0.0.2')
        self.assertEqual(self.prepare('jbm-v0.0.2'), '0.0.2')
        self.assertEqual(self.prepare('janusos-v0.0.2'), '0.0.2')

    def test_needs_a_newer_jbm_than_this_tree_s(self):
        self.git('tag', 'jbm-v0.0.10')
        self.needs({'jbm': '0.0.10'})
        self.stops('JanusOS needs JBM 0.0.10, and the one of this tree is 0.0.2', self.prepare,
                   'janusos-v0.0.2')

    def test_does_not_say_what_it_needs(self):
        for needs in ({}, None, '0.0.1', {'jbm': '0.1'}, {'jbm': None}, {'jbm': 'v0.0.1'}):
            with self.subTest(needs=needs):
                self.needs(needs)
                self.stops('needs.jbm is no number', self.prepare, 'janusos-v0.0.2')

    def test_no_jbm_for_a_watch(self):
        # A table of models more than the released JBMs were for
        both = release.table()['models']
        self.git('tag', '-d', 'v0.0.1')
        self.table(models=both[:1])
        self.commit('one watch')
        self.git('tag', 'v0.0.1')
        self.table(models=both)
        self.commit('a watch more')
        self.on_main()
        self.git('tag', 'janusos-v0.0.2')
        why = 'there is no JBM for the HK10 ULTRA3: none released from 0.0.1 on is for it'
        self.assertNotIn('Pro Max', self.stops(why, self.prepare, 'janusos-v0.0.2'))
        self.git('tag', '-d', 'janusos-v0.0.2')
        # To be released first
        self.assertEqual(self.prepare(program='janusos'), '0.0.2-' + self.hash)
        self.assertIn('note: ' + why, self.said[-2])
        self.git('tag', 'jbm-v0.0.2')
        self.git('tag', 'janusos-v0.0.2')
        self.assertEqual(self.prepare('jbm-v0.0.2'), '0.0.2')
        self.assertEqual(self.prepare('janusos-v0.0.2'), '0.0.2')
        self.assertIn('for the HK10 Pro Max+, the HK10 ULTRA3, the last', self.said[-1])

    def test_jbm_for_a_watch_is_too_old(self):
        both = release.table()['models']
        self.number('jbm', '0.0.10')
        self.commit('JBM is ahead')
        for tag, models in (('jbm-v0.0.9', both[:1]), ('jbm-v0.0.8', both), ('', both)):
            self.table(models=models, needs={'jbm': '0.0.9'})
            self.commit(tag or 'next')
            if tag:
                self.git('tag', tag)
        self.on_main()
        self.git('tag', 'janusos-v0.0.2')
        self.stops('no JBM for the HK10 ULTRA3: none released from 0.0.9 on', self.prepare,
                   'janusos-v0.0.2')

    def test_form(self):
        for tag in ('v0.0.2', 'v0.0.1', '0.0.2', 'jbm-0.0.2', 'janus-v0.0.2', 'jbm-v0.0.2-rc1',
                    'jbm-v00.0.2', 'jbm-v0.2', 'jbm-v0.0.2.0', 'jbm-va.b.c', 'janusos-v',
                    'jbm-v0.0.2 ', 'jbm-v0.0.2-v0.0.2', 'JBM-v0.0.2', 'both-v0.0.2', ''):
            with self.subTest(tag=tag):
                self.stops('not of the form', prepare.programs, tag, None)

    def test_what_to_look_at(self):
        self.assertEqual(prepare.programs('jbm-v0.0.2', None), ['jbm'])
        self.assertEqual(prepare.programs('janusos-v10.20.30', None), ['janusos'])
        self.assertEqual(prepare.programs(None, 'both'), ['jbm', 'janusos'])
        self.assertEqual(prepare.programs(None, 'janusos'), ['janusos'])

    def test_number_is_not_the_tag(self):
        self.number('janusos', '0.0.3')
        self.commit('JanusOS is ahead')
        self.on_main()
        self.git('tag', 'janusos-v0.0.2')
        self.stops('the tag is janusos-v0.0.2 and the number in main/Kconfig 0.0.3', self.prepare,
                   'janusos-v0.0.2')
        self.git('tag', 'jbm-v0.0.3')
        self.stops('the tag is jbm-v0.0.3 and the number in jbm/Kconfig 0.0.2', self.prepare,
                   'jbm-v0.0.3')

    def test_lower_than_the_last(self):
        self.git('tag', 'jbm-v0.0.2')
        self.git('tag', 'janusos-v0.0.2')
        self.git('tag', 'jbm-v0.0.12')
        for tag in ('jbm-v0.0.2', None):
            self.stops('0.0.2 is not higher than the last release of jbm, jbm-v0.0.12',
                       self.prepare, tag, 'jbm')
        self.assertEqual(self.prepare('janusos-v0.0.2'), '0.0.2')

    def test_joint_release_counts_for_both(self):
        for program in release.PROGRAMS:
            self.number(program, '0.0.1')
        self.commit('as it was')
        self.on_main()
        for program in release.PROGRAMS:
            self.git('tag', program + '-v0.0.1')
            self.stops('0.0.1 is not higher than the last release of %s, v0.0.1' % program,
                       self.prepare, program + '-v0.0.1')

    def test_number_left_as_it_was(self):
        self.git('tag', 'jbm-v0.0.2')
        self.commit('after')
        self.stops('0.0.2 is not higher than the last release of jbm, jbm-v0.0.2', self.prepare,
                   program='jbm')
        self.prepare(program='janusos')

    def test_dirty(self):
        self.git('tag', 'jbm-v0.0.2')
        (self.top / 'note').write_text('x')
        self.stops(r'(?s)differs from its commit.*\?\? note', self.prepare, 'jbm-v0.0.2')
        (self.top / 'note').unlink()
        append(self.top / 'main' / 'Kconfig')
        self.stops('(?s)differs from its commit.*M main/Kconfig', self.prepare, 'jbm-v0.0.2')

    def test_not_on_main(self):
        self.commit('ahead of the server')
        self.git('tag', 'janusos-v0.0.2')
        self.stops('is not on origin/main', self.prepare, 'janusos-v0.0.2')

    def test_tag_elsewhere(self):
        self.stops('there is no tag jbm-v0.0.2 here', self.prepare, 'jbm-v0.0.2')
        self.git('tag', 'jbm-v0.0.2')
        self.commit('after')
        self.on_main()
        self.stops('the tag jbm-v0.0.2 is on', self.prepare, 'jbm-v0.0.2')

    def script(self, *args):
        """prepare.py of this tree as the workflow runs it: its output for the jobs after it."""
        to = self.top / 'tools' / 'release'
        for name in ('prepare.py', 'release.py'):
            shutil.copy(Path(release.HERE, name), to)
        (self.top / '.git' / 'info' / 'exclude').write_text('*.py\n__pycache__\n/github\n')
        r = subprocess.run([sys.executable, '-I', str(to / 'prepare.py'), *args, '--github',
                            str(self.top / 'github')], env=GIT, capture_output=True, text=True)
        out = self.top / 'github'
        return r, dict(line.split('=', 1) for line in out.read_text().split('\n')[:-1]) \
            if out.exists() else None

    def test_output_of_a_tag(self):
        self.git('tag', 'janusos-v0.0.2')
        r, out = self.script('--tag', 'janusos-v0.0.2')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(out['release'], 'true')
        self.assertEqual(json.loads(out['releases']),
                         [{'program': 'janusos', 'version': '0.0.2', 'partners': 'jbm@v0.0.1'}])
        self.assertEqual(json.loads(out['partners']), ['jbm@v0.0.1'])

    def test_output_of_a_rehearsal(self):
        # On a tag too: nothing is given out
        self.number('janusos', '0.0.10')
        self.commit('JanusOS is ahead')
        self.on_main()
        r, out = self.script('--program', 'both')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(out['release'], 'false')
        self.assertEqual(json.loads(out['releases']),
                         [{'program': 'jbm', 'version': '0.0.2-' + self.hash,
                           'partners': 'janusos@v0.0.1 jbm@v0.0.1'},
                          {'program': 'janusos', 'version': '0.0.10-' + self.hash,
                           'partners': 'jbm@v0.0.1'}])
        self.assertEqual(json.loads(out['partners']), ['janusos@v0.0.1', 'jbm@v0.0.1'])

    def test_both_say_why(self):
        self.changes({'jbm': {}, 'janusos': {}})
        r, out = self.script('--program', 'both')
        self.assertEqual((r.returncode, out), (1, None))
        for program in release.PROGRAMS:
            self.assertIn('does not say what is new in %s 0.0.2' % program, r.stderr)
        for args in ((), ('--tag', 'jbm-v0.0.2', '--program', 'jbm'), ('--program', 'janus')):
            self.assertEqual(self.script(*args)[0].returncode, 2)

    def partners(self, program, tag=None):
        return prepare.partners(str(self.top), program, tag)

    def test_tried_with_the_joint_release(self):
        self.git('tag', 'jbm-v0.0.2')
        self.assertEqual(self.partners('jbm', 'jbm-v0.0.2'), ['janusos@v0.0.1', 'jbm@v0.0.1'])
        self.git('tag', '-d', 'jbm-v0.0.2')
        self.assertEqual(self.partners('jbm'), ['janusos@v0.0.1', 'jbm@v0.0.1'])
        self.assertEqual(self.partners('janusos'), ['jbm@v0.0.1'])

    def test_tried_with_the_last_and_the_oldest_jbm(self):
        self.git('tag', 'jbm-v0.0.2')
        for tag in ('jbm-v0.0.9', 'jbm-v0.0.10'):
            self.commit(tag)
            self.git('tag', tag)
        self.git('tag', 'janusos-v0.0.2')
        self.assertEqual(self.partners('janusos', 'janusos-v0.0.2'),
                         ['jbm@jbm-v0.0.10', 'jbm@v0.0.1'])
        self.table(needs={'jbm': '0.0.9'})
        self.assertEqual(self.partners('janusos'), ['jbm@jbm-v0.0.10', 'jbm@jbm-v0.0.9'])
        self.table(needs={'jbm': '0.0.10'})
        self.assertEqual(self.partners('janusos'), ['jbm@jbm-v0.0.10'])
        # Released again: with the JBM before it, not with itself
        self.assertEqual(self.partners('jbm', 'jbm-v0.0.10')[1], 'jbm@jbm-v0.0.9')

    def test_tried_with_a_janusos_that_is_on_watches(self):
        self.git('tag', 'janusos-v0.0.2')
        self.commit('later')
        self.git('tag', 'janusos-v0.0.3')
        self.git('tag', 'jbm-v0.0.2')
        # Both tags pushed at once: 0.0.3 is this very commit's
        self.assertEqual(self.partners('jbm', 'jbm-v0.0.2'),
                         ['janusos@janusos-v0.0.2', 'jbm@v0.0.1'])

    def test_nothing_to_try_it_with(self):
        self.git('tag', '-d', 'v0.0.1')
        self.stops('no release to try jbm with: no tag v0.0.1 is here', self.partners, 'jbm')
        self.git('tag', 'v0.0.1', 'HEAD~1')
        # Not with a JBM too old for it
        self.table(needs={'jbm': '0.0.2'})
        self.commit('needs its own JBM')
        self.on_main()
        self.assertEqual(self.partners('janusos'), [])
        r, out = self.script('--program', 'janusos')
        self.assertEqual((r.returncode, out), (1, None))
        self.assertIn('rehearse both', r.stderr)
        r, out = self.script('--program', 'both')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(out['partners']), ['janusos@v0.0.1', 'jbm@v0.0.1'])


class Partner(Tree):
    """The trees of released programs; what is built of them is not tried here."""

    def setUp(self):
        super().setUp()
        for path in ('manifest/west.yml', 'zephyr/patches.yml', 'zephyr/patches/a.patch',
                     'third_party/zephyr/a.c', '.west/config'):
            (self.top / path).parent.mkdir(parents=True, exist_ok=True)
            (self.top / path).write_text(path)
        (self.top / '.gitignore').write_text('/third_party/\n/.west/\n/out/\n')
        # Fails twice, as a server that has too much to do, and for good where west would have to
        # begin a workspace: it begins none inside another
        setup = self.top / 'tools' / 'setup.sh'
        setup.write_text('#!/bin/sh\n[ -e .west/config ] || exit 1\n'
                         'echo "$WEST_UPDATE_OPTIONS $ZEPHYR_BASE" >> tries\n'
                         '[ $(wc -l < tries) = 3 ] && mkdir .venv\n')
        setup.chmod(0o755)
        self.commit('a workspace')
        self.git('tag', 'jbm-v0.0.2')
        self.tree = self.top / 'out' / 'tree'
        self.log = str(self.top / 'log')

    def workspace(self, **kw):
        partner.checkout('jbm-v0.0.2', str(self.tree), str(self.top))
        return partner.workspace('jbm-v0.0.2', str(self.tree), self.log, str(self.top),
                                 say=self.say, **kw)

    def test_name(self):
        self.assertEqual(partner.parse('jbm@v0.0.1'), ('jbm', '0.0.1', 'v0.0.1'))
        self.assertEqual(partner.parse('janusos@v0.0.1'), ('janusos', '0.0.1', 'v0.0.1'))
        self.assertEqual(partner.parse('jbm@jbm-v0.0.12'), ('jbm', '0.0.12', 'jbm-v0.0.12'))
        for name in ('jbm', 'jbm@', 'jbm@v0.0.2', 'jbm@janusos-v0.0.2', 'janus@v0.0.1', '@v0.0.1',
                     'jbm@jbm-v0.0.2-rc1', 'jbm@../jbm-v0.0.2'):
            self.stops('is no program and its release', partner.parse, name)

    def test_checkout(self):
        self.number('jbm', '0.0.3')
        self.commit('after')
        append(self.top / 'main' / 'Kconfig')
        self.workspace()
        # The version it was released as, in a tree that changed since
        self.assertEqual(release.version('jbm', str(self.tree)), '0.0.2')
        self.assertRegex(release.version('janusos', str(self.tree)), '^0.0.2-.......$')

    def test_same_sources(self):
        self.commit('after')
        env = self.workspace()
        self.assertEqual(env['ZEPHYR_BASE'], str(self.tree / 'third_party' / 'zephyr'))
        self.assertEqual(env['PATH'], os.environ['PATH'])
        self.assertEqual((self.tree / '.west' / 'config').read_text(), '.west/config')
        self.assertTrue((self.tree / 'third_party/zephyr/a.c').samefile(
            self.top / 'third_party/zephyr/a.c'))
        self.assertFalse((self.tree / 'tries').exists())
        shutil.rmtree(self.top / 'third_party')
        self.stops('no workspace here, no .*/third_party ', self.workspace)
        shutil.rmtree(self.top / '.west')
        self.stops('no workspace here, no .*/.west ', self.workspace)

    def test_other_sources(self):
        for path in ('manifest/west.yml', 'zephyr/patches.yml', 'zephyr/patches/b.patch',
                     'tools/setup.sh'):
            with self.subTest(path=path):
                append(self.top / path)
                self.git('add', '-A')
                env = self.workspace(pauses=(0, 0, 0))
                self.assertFalse((self.tree / 'third_party').exists())
                self.assertEqual((self.tree / 'tries').read_text(), '--narrow -o=--depth=1 \n' * 3)
                self.assertEqual(env['PATH'].split(os.pathsep)[0], str(self.tree / '.venv/bin'))
                self.assertEqual(env['ZEPHYR_BASE'], str(self.tree / 'third_party' / 'zephyr'))
                self.git('reset', '-q', '--hard')
        append(self.top / 'manifest/west.yml')
        self.stops('is not to be had', self.workspace, pauses=(0,))

    def test_not_what_was_released(self):
        # A build that leaves its version alone, as west would
        west = self.top / 'west'
        west.write_text('#!/bin/sh\nmkdir -p build/jbm/zephyr build/jbm/bridge tools/release\n'
                        'cd build/jbm && touch zephyr/zephyr.elf bridge/janus_bridge\n'
                        'touch ftab_sim.bin ftab_sim_backup.bin\n'
                        'printf "$VERSION" > zephyr/zephyr.bin\n'
                        'touch ../../tools/release/install.bridge\n')
        west.chmod(0o755)
        partner.checkout('jbm-v0.0.2', str(self.tree), str(self.top))
        (self.tree / 'build').mkdir()
        for version, right in (('0.0.2', True), ('0.0.2-1a2b3c4', False), ('0.0.1', False),
                               ('0.0.2+debug', False)):
            args = ('jbm@jbm-v0.0.2', str(self.tree),
                    dict(os.environ, PATH='%s:%s' % (self.top, os.environ['PATH']),
                         VERSION=version + '\\0'), str(self.top), 1)
            with self.subTest(version=version):
                if right:
                    partner.build(*args, say=self.say)
                    d = partner.opened(str(self.top), args[0], str(self.top / 'opened'))
                    self.assertEqual(sorted(os.listdir(d)), [
                        'bridge', 'ftab_sim.bin', 'ftab_sim_backup.bin', 'install.bridge',
                        'zephyr'])
                else:
                    self.stops('does not call itself 0.0.2', partner.build, *args, say=self.say)

    def test_none_built(self):
        self.stops(r'there is no .*jbm@v0.0.1.tar to try it with: build it, .* jbm@v0.0.1',
                   partner.opened, str(self.top), 'jbm@v0.0.1', str(self.top))


class Table(Quiet):
    def setUp(self):
        super().setUp()
        self.t = release.table()

    def test_this_tree(self):
        for program in release.PROGRAMS:
            self.assertRegex(release.number(program), r'^\d+\.\d+\.\d+$')
        self.assertLessEqual(release.order(release.needs_jbm(self.t)),
                             release.order(release.number('jbm')))
        watches = Path(ROOT, 'tools/webota/src/watches.js').read_text()
        for m in self.t['models']:
            self.assertIn("key: '%s'" % m['name'], watches)
            self.assertIn("name: '%s'" % m['title'], watches)
        # Not set yet, or an address
        self.assertRegex(self.t['page'], r'^(not set yet: .*|https://[^ /]+/[^ ]*)$')
        with open(Path(ROOT, release.CHANGES), encoding='utf-8') as c:
            said = json.load(c)
        self.assertEqual(list(said), list(release.PROGRAMS))
        for program, numbers in said.items():
            for number in numbers:
                self.assertRegex(number, '^%s$' % release.NUMBER.pattern)
                release.changes(program, number)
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
        for program, names in (
                ('janusos', ['janus-%s-v0.0.2-ram.zip', 'janus-%s-v0.0.2-trace.zip',
                             'janus-%s-v0.0.2.zip']),
                ('jbm', ['jbm-%s-v0.0.2-debug-install.zip', 'jbm-%s-v0.0.2-debug-update.zip',
                         'jbm-%s-v0.0.2-install.zip', 'jbm-%s-v0.0.2-ram.zip',
                         'jbm-%s-v0.0.2-update.zip'])):
            t = release.only(self.t, program)
            self.assertEqual(sorted(k['file'] for k in release.packages(t, '0.0.2')),
                             [n % m for m in ('hk10promaxplus', 'hk10ultra3') for n in names])
            self.assertEqual(release.symbols_name(program, '0.0.2'),
                             'symbols-%s-v0.0.2.tar.xz' % program)
            self.assertEqual({release.program_of(f) for f in t['firmware']}, {program})

    def test_tags_that_start_the_workflow(self):
        text = Path(ROOT, '.github', 'workflows', 'release.yml').read_text()
        globs = re.findall(r"'([^']*)'", re.search(r'^    tags: \[(.*)\]$', text, re.M).group(1))
        for tag, starts in (('jbm-v0.0.2', 1), ('janusos-v0.0.12', 1), ('v0.0.2', 0),
                            ('janus-v0.0.2', 0), ('jbm-0.0.2', 0)):
            self.assertEqual(sum(fnmatch.fnmatch(tag, g) for g in globs), starts, tag)

    def test_a_job_for_each_model(self):
        r = subprocess.run([sys.executable, '-I', build.__file__, '--matrix'], check=True,
                           capture_output=True, text=True)
        self.assertEqual(json.loads(r.stdout), ['hk10promaxplus', 'hk10ultra3'])

    def test_pick(self):
        self.stops('no model x: there are hk10promaxplus, hk10ultra3', release.pick,
                   self.t['models'], ['x'], 'model')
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
        about = release.about(release.table(), 'jbm', '0.0.1', seconds, [])
        self.assertEqual(about['date'], '2026-12-31')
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


class Packages(Quiet):
    """Made-up firmware for both watches, packaged; each test spoils something before or after."""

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
        # What is new in one program is not what is new in the other
        new = mock.patch.object(release, 'changes', lambda program, number: {
            'en': ['%s %s' % (program, number), 'more'], 'zh': ['新的 ' + program, '更多']})
        new.start()
        self.addCleanup(new.stop)
        self.all_firmware()

    def firmware(self, m, f, version='0.0.1', size=5000, more='', name=None, slot=None,
                 without=None, when=1798673400, knows=None):
        """What build.py would leave, of a program of size bytes and options more, one of those it
        needs left out, of a commit of the time when, 2026-12-30T23:30:00Z, and with the keys of
        the watches that it knows."""
        d = Path(release.firmware_dir(str(self.top), m, f))
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir(parents=True)
        whole = release.with_variant(version, f['variant'])
        program = {'main': 'JanusOS', 'jbm': 'Janus Boot Manager'}[f['app']]
        text = b'%s %s\0' % ((name or program).encode(), whole.encode())
        # A JanusOS has the key of the watch it is for, a JBM those of all that it knows
        keys = [m['name']] if f['app'] == 'main' else [n['name'] for n in self.t['models']]
        text += b''.join(k.encode() + b'\0' for k in (keys if knows is None else knows))
        data = struct.pack('<2I', 0x20001000, 0x10000101) + text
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
        if f['app'] == 'main':
            needs['JANUS_MODEL'] = '"%s"' % m['name']
        needs.pop(without, None)
        (d / 'config').write_text('# CONFIG_SHELL is not set\nCONFIG_JANUS_TEST_CODE_PAD=0\n'
                                  'CONFIG_NAND_TEST_FAIL_ERASES=""\nCONFIG_LV_USE_TLSF=y\n' +
                                  ''.join('CONFIG_%s=%s\n' % o for o in needs.items()) + more)
        b = {'model': m['name'], 'board': m['board'], 'firmware': f['name'], 'version': whole,
             'commit': '', 'time': when, 'slots': slots, 'third_party': ['zephyr'],
             'sha256': {p.name: release.sha256(p) for p in sorted(d.iterdir())}}
        (d / 'build.json').write_text(json.dumps(b))
        return d

    def all_firmware(self, **kw):
        """Of both programs, as the continuous integration builds it."""
        for m in self.t['models']:
            for f in self.t['firmware']:
                self.firmware(m, f, **kw)

    def row(self, firmware, model=0):
        return (self.t['models'][model],
                next(f for f in self.t['firmware'] if f['name'] == firmware))

    def make(self, program='janusos', version='0.0.1'):
        return package.make(str(self.top), program, version, self.t, say=self.say)

    def verify(self, program='janusos', version='0.0.1', webota=None):
        return verify.verify(str(self.top), program, version, self.t, say=self.say, webota=webota)

    def dist(self, program='janusos'):
        return self.top / program / 'dist'

    def files(self, program):
        return sorted(p.name for p in self.dist(program).iterdir())

    def sum_again(self, program='janusos'):
        package.write_sums(str(self.dist(program)))

    def test_files_of_jbm(self):
        self.assertEqual(self.make('jbm'), '0.0.1')
        self.assertEqual(self.files('jbm'), sorted(
            ['NOTICE', 'SHA256SUMS', 'about.json', 'symbols-jbm-v0.0.1.tar.xz'] +
            ['jbm-%s-v0.0.1-%s.zip' % (m, end) for m in ('hk10promaxplus', 'hk10ultra3')
             for end in ('install', 'update', 'ram', 'debug-install', 'debug-update')]))
        # None of them is installed in QEMU: JBM puts itself in otherwise
        self.assertEqual(self.verify('jbm'), [])
        self.assertFalse((self.top / 'janusos').exists())

    def test_files_of_janusos(self):
        self.assertEqual(self.make('janusos'), '0.0.1')
        self.assertEqual(self.files('janusos'), sorted(
            ['NOTICE', 'SHA256SUMS', 'about.json', 'symbols-janusos-v0.0.1.tar.xz'] +
            ['janus-%s-v0.0.1%s.zip' % (m, end) for m in ('hk10promaxplus', 'hk10ultra3')
             for end in ('', '-trace', '-ram')]))
        self.assertEqual([os.path.basename(p) for p, _ in self.verify('janusos')],
                         ['janus-%s-v0.0.1%s.zip' % (m, end)
                          for m in ('hk10promaxplus', 'hk10ultra3') for end in ('', '-trace')])
        self.assertFalse((self.top / 'jbm').exists())

    def test_same_again(self):
        for program in release.PROGRAMS:
            self.make(program)
            dist = self.dist(program)
            subprocess.run(['sha256sum', '--check', '--quiet', 'SHA256SUMS'], cwd=dist, check=True)
            first = (dist / 'SHA256SUMS').read_text(), (dist.parent / 'notes.md').read_text()
            self.all_firmware()
            self.make(program)
            self.assertEqual(((dist / 'SHA256SUMS').read_text(),
                              (dist.parent / 'notes.md').read_text()), first)

    def test_other_program_does_not_matter(self):
        # Of another number, another commit's day, or not there at all
        for program, other in (('jbm', 'main'), ('janusos', 'jbm')):
            with self.subTest(program=program):
                self.all_firmware()
                self.make(program)
                first = (self.dist(program) / 'SHA256SUMS').read_text()
                for f in self.t['firmware']:
                    if f['app'] == other:
                        self.firmware(self.t['models'][0], f, version='7.8.9', when=1)
                        shutil.rmtree(release.firmware_dir(str(self.top), self.t['models'][1], f))
                self.make(program)
                self.verify(program)
                self.assertEqual((self.dist(program) / 'SHA256SUMS').read_text(), first)

    def test_notes(self):
        for program, has, has_not in (
                ('jbm', ('jbm-hk10ultra3-v0.0.1-install.zip',
                         'jbm-hk10ultra3-v0.0.1-update.zip', '### Who needs it', '`debug`'),
                 ('janus-hk10', '`trace`', '### What it needs', '-debug-', '-ram.zip')),
                ('janusos', ('janus-hk10ultra3-v0.0.1.zip', '### What it needs',
                             'Janus Boot Manager (JBM) 0.0.1 or a later one', '`trace`'),
                 ('jbm-hk10', '`debug`', '### Who needs it', '-trace.zip', '-ram.zip'))):
            with self.subTest(program=program):
                self.make(program)
                notes = (self.top / program / 'notes.md').read_text()
                new = release.changes(program, '0.0.1')
                for n in (*has, 'symbols-%s-v0.0.1.tar.xz' % program, self.t['page'], *new['en'],
                          *new['zh'], 'writes nothing'):
                    self.assertIn(n, notes)
                for n in (*has_not, 'tools/webota', '%('):
                    self.assertNotIn(n, notes)
                self.assertLess(notes.index(new['en'][-1]), notes.index(new['zh'][0]))

    def test_about(self):
        # As janus-webota's tools/release.mjs reads it, key by key
        want = {'format': 2, 'version': '0.0.1', 'date': '2026-12-30',
                'watches': ['hk10promaxplus', 'hk10ultra3']}
        for program, more in (('jbm', {}), ('janusos', {'needs': {'jbm': '0.0.1'}})):
            self.make(program)
            path = self.dist(program) / 'about.json'
            self.assertEqual(json.loads(path.read_text()), {
                **want, 'program': program, 'changes': release.changes(program, '0.0.1'), **more})
            self.assertIn('  about.json\n', (self.dist(program) / 'SHA256SUMS').read_text())
            about = json.loads(path.read_text())
            for key, value in (('version', '0.0.2'), ('date', '2026-12-31'), ('format', 1),
                               ('program', 'janus'), ('needs', {'jbm': '0.0.0'}),
                               ('watches', ['hk10ultra3']), ('watches', None),
                               ('changes', {'en': ['one'], 'zh': ['一']}), ('more', 1)):
                with self.subTest(program=program, key=key, value=value):
                    path.write_text(json.dumps(dict(about, **{key: value})))
                    self.sum_again(program)
                    self.stops('about.json: its %s is ' % key, self.verify, program)
            path.write_text('{')
            self.sum_again(program)
            self.stops('about.json does not read', self.verify, program)
            path.unlink()
            self.stops('about.json is missing', self.verify, program)

    def test_about_a_rehearsal(self):
        self.all_firmware(version='0.0.1-1a2b3c4')
        for program in release.PROGRAMS:
            self.make(program, '0.0.1-1a2b3c4')
            self.verify(program, '0.0.1-1a2b3c4')
            about = json.loads((self.dist(program) / release.ABOUT).read_text())
            self.assertEqual((about['version'], about['changes']),
                             ('0.0.1-1a2b3c4', release.changes(program, '0.0.1')))

    def test_watch_without_a_package_the_page_takes(self):
        for program, without in (('janusos', 'janus'), ('jbm', 'jbm')):
            t = release.only(self.t, program)
            self.assertEqual(package.watches(t, program), ['hk10promaxplus', 'hk10ultra3'])
            t['firmware'] = [f for f in t['firmware'] if f['name'] != without]
            why = self.stops('no package of the kind %s for hk10ultra3' % without, package.watches,
                             t, program)
            self.assertIn('no package of the kind %s for hk10promaxplus' % without, why)

    def test_a_watch_s_firmware_is_missing(self):
        # One of it, and all: neither is a release for the other watch alone
        for program in release.PROGRAMS:
            self.make(program)
            rows = [f for f in self.t['firmware'] if release.program_of(f) == program]
            for gone in rows[:1], rows:
                with self.subTest(program=program, gone=[f['name'] for f in gone]):
                    for f in gone:
                        shutil.rmtree(release.firmware_dir(str(self.top), self.t['models'][1], f),
                                      ignore_errors=True)
                    for step in self.make, self.verify:
                        why = self.stops('no build of', step, program)
                        for f in gone:
                            self.assertIn('no build of %s for hk10ultra3' % f['name'], why)
                        self.assertNotIn('for hk10promaxplus', why)

    def test_a_watch_s_files_are_missing(self):
        for program in release.PROGRAMS:
            for m in self.t['models']:
                with self.subTest(program=program, model=m['name']):
                    self.make(program)
                    gone = [n for n in self.files(program) if '-%s-' % m['name'] in n]
                    self.assertEqual(len(gone), {'jbm': 5, 'janusos': 3}[program])
                    for n in gone:
                        (self.dist(program) / n).unlink()
                    # As if none was ever meant
                    path = self.dist(program) / release.ABOUT
                    about = json.loads(path.read_text())
                    about['watches'].remove(m['name'])
                    path.write_text(json.dumps(about))
                    self.sum_again(program)
                    why = self.stops('is missing', self.verify, program)
                    for n in gone:
                        self.assertIn('%s is missing' % n, why)

    def test_firmware_of_another_watch(self):
        for firmware in (f['name'] for f in self.t['firmware']):
            for a, b in ((0, 1), (1, 0)):
                with self.subTest(firmware=firmware, of=a):
                    (have, f), (want, _) = self.row(firmware, a), self.row(firmware, b)
                    d = Path(release.firmware_dir(str(self.top), want, f))
                    shutil.rmtree(d)
                    shutil.copytree(release.firmware_dir(str(self.top), have, f), d)
                    why = 'built as the model %s, not %s' % (have['name'], want['name'])
                    self.stops(why, self.make, release.program_of(f))
                    # Called another's by hand
                    said = json.loads((d / 'build.json').read_text())
                    (d / 'build.json').write_text(json.dumps(dict(said, model=want['name'])))
                    self.stops('built as the board %s, not %s' % (have['board'], want['board']),
                               self.make, release.program_of(f))
                    self.firmware(want, f)

    def test_no_commit_no_date(self):
        self.all_firmware(when=0)
        self.stops('does not know its commit', self.make)

    def test_symbols(self):
        for program, one, builds in (('jbm', 'jbm-debug', 4), ('janusos', 'janus-trace', 6)):
            self.make(program)
            top = 'symbols-%s-v0.0.1' % program
            with tarfile.open(self.dist(program) / (top + '.tar.xz')) as t:
                self.assertEqual(len(t.getnames()), builds * 4)
                f = t.extractfile('%s/hk10ultra3/%s/zephyr.elf' % (top, one))
                self.assertEqual(f.read(), b'zephyr.elf of %s for hk10ultra3' % one.encode())

    def test_versions_differ(self):
        self.firmware(*self.row('jbm', 1), version='0.0.1-1a2b3c4')
        self.stops('more than one version', self.make, 'jbm')
        self.make('janusos')

    def test_not_the_version_asked_for(self):
        self.stops('the firmware is 0.0.1, not 0.0.2', self.make, 'jbm', '0.0.2')

    def test_firmware_changed_after_the_build(self):
        d = self.firmware(*self.row('janus'))
        append(d / 'zephyr.bin')
        self.stops('not the file that was built', self.make)

    def test_package_changed_after_the_sums(self):
        self.make()
        p = self.dist() / 'janus-hk10promaxplus-v0.0.1.zip'
        data = bytearray(p.read_bytes())
        data[2000] ^= 1
        p.write_bytes(data)
        why = self.stops('%s is not the file SHA256SUMS has the sum of' % p.name, self.verify)
        self.assertIn('its zephyr.bin is not the one built', why)

    def test_files(self):
        self.make()
        # One of the other program's too, and what the joint release had
        for name in ('more.zip', 'jbm-hk10promaxplus-v0.0.1-update.zip', 'release.json'):
            (self.dist() / name).write_text('x')
            self.stops('%s is none of the release\'s files' % name, self.verify)
            (self.dist() / name).unlink()
        (self.dist() / 'NOTICE').unlink()
        self.stops('NOTICE is missing', self.verify)

    def swap(self, a, b, of=None):
        """b's place taken by a, both of one program, or a of the program of."""
        program = 'jbm' if b.startswith('jbm') else 'janusos'
        shutil.copy(self.dist(of or program) / a, self.dist(program) / b)
        self.sum_again(program)

    def test_another_watch_s(self):
        self.make()
        self.swap('janus-hk10ultra3-v0.0.1.zip', 'janus-hk10promaxplus-v0.0.1.zip')
        self.stops('its model reads as hk10ultra3, not hk10promaxplus', self.verify)

    def test_every_package_of_another_watch(self):
        # Each kind, either way round. The page would also find no package for the watch
        for program in release.PROGRAMS:
            self.make(program)
            for name in self.files(program):
                if not name.endswith('.zip'):
                    continue
                own = name.split('-')[1]
                other = {'hk10promaxplus': 'hk10ultra3', 'hk10ultra3': 'hk10promaxplus'}[own]
                with self.subTest(name=name):
                    had = (self.dist(program) / name).read_bytes()
                    self.swap(name.replace(own, other), name)
                    why = self.stops('%s: its model reads as %s, not %s'
                                     % (re.escape(name), other, own), self.verify, program)
                    plain = re.sub('.*-v0.0.1|.zip', '', name)
                    if plain in ('', '-install', '-update'):
                        self.assertIn('%s lacks the ' % own, why)
                    (self.dist(program) / name).write_bytes(had)
                    self.sum_again(program)
                    self.verify(program)

    def page(self, package='', kind=''):
        """A checkout of Janus-WebOTA as far as read.mjs goes: a library with its interface, which
        is that of tools/webota/src/ but for what is inflated by whom and how a refusal is said,
        and with package or kind in place of a part of it."""
        lib = self.top / 'webota' / 'lib'
        lib.mkdir(parents=True, exist_ok=True)
        src = Path(ROOT, 'tools', 'webota', 'src').as_uri()
        (lib / 'protocol.js').write_text("export * from '%s/protocol.js';\n" % src)
        (lib / 'package.js').write_text("""
import * as src from '%s/package.js';
export const { imageData, unsparse } = src;
export async function readPackage(buf, inflate) {
  if (inflate(Uint8Array.of(3, 0)).length !== 0) throw new Error('not inflated');
  return src.readPackage(buf);
}
export function checkHcpu(body) { return { ok: src.checkHcpu(body).ok }; }
""" % src if not package else package)
        (lib / 'kind.js').write_text(kind or "export * from '%s/kind.js';\n" % src)
        return str(lib.parent)

    def test_page_that_is_out(self):
        for program in release.PROGRAMS:
            self.make(program)
            self.said.clear()
            self.verify(program, webota=self.page())
            self.assertIn('also read by the page that is out', self.said[-1])
            self.said.clear()
            self.verify(program)
            self.assertIn('not read by the page that is out', self.said[-1])

    def test_page_that_is_out_reads_something_else(self):
        src = Path(ROOT, 'tools', 'webota', 'src').as_uri()
        self.make()
        own = "import * as src from '%s/package.js';\n" \
              "export const { readPackage, unsparse } = src;\n" % src
        for given, why in (
                ({'kind': "export const packageKind = () => ({ kind: 'code', version: '0.0.1', "
                          "program: 'janus', model: 'hk10ultra3' });"},
                 'its kind reads as code, not janus'),
                ({'package': own + 'export const checkHcpu = () => ({ ok: true });\n'
                  'export function imageData(body) {\n'
                  '  const d = src.imageData(body);\n'
                  '  if (d[0] !== 0x4a) d[9] ^= 1; // not of /sys, whose form begins so\n'
                  '  return d;\n}'},
                 'its zephyr.bin is not the one built'),
                ({'package': own + 'export const { imageData } = src;\n'
                  'export const checkHcpu = () => ({ ok: false });'},
                 'its program: not linked for the watch')):
            with self.subTest(why=why):
                said = self.stops('v0.0.1.zip: to the page that is out, ' + why, self.verify,
                                  webota=self.page(**given))
                # That of the browser tools, which reads them as they are, says nothing
                self.assertNotIn('.zip: its', said)

    def test_page_that_is_out_does_not_read(self):
        src = Path(ROOT, 'tools', 'webota', 'src').as_uri()
        self.make()
        self.stops('there is no library of the page in .*nothing', self.verify,
                   webota=str(self.top / 'nothing'))
        self.stops('the page that is out does not read a package: zip-broken', self.verify,
                   webota=self.page("export * from '%s/package.js';\nexport async function "
                                    "readPackage() { throw new Error('zip-broken'); }" % src))
        # Another interface is not taken for a package that is right
        self.stops('does not read a package: kind.js has no packageKind', self.verify,
                   webota=self.page(kind='export const kindOf = 1;'))

    def test_another_kind(self):
        self.make('jbm')
        self.swap('jbm-hk10promaxplus-v0.0.1-install.zip', 'jbm-hk10promaxplus-v0.0.1-update.zip')
        self.stops('its kind reads as stock, not jbm', self.verify, 'jbm')

    def test_another_variant(self):
        self.make('jbm')
        self.swap('jbm-hk10promaxplus-v0.0.1-debug-update.zip',
                  'jbm-hk10promaxplus-v0.0.1-update.zip')
        self.stops('its version reads as 0.0.1.debug, not 0.0.1', self.verify, 'jbm')

    def test_what_is_for_ram(self):
        for had, name, why in (
                ('janus-hk10promaxplus-v0.0.1.zip', 'janus-hk10promaxplus-v0.0.1-ram.zip',
                 'its kind reads as janus, not ram'),
                ('janus-hk10promaxplus-v0.0.1-ram.zip', 'janus-hk10promaxplus-v0.0.1.zip',
                 'its kind reads as ram, not janus'),
                ('janus-hk10ultra3-v0.0.1-ram.zip', 'janus-hk10promaxplus-v0.0.1-ram.zip',
                 'its model reads as hk10ultra3, not hk10promaxplus'),
                ('jbm-hk10promaxplus-v0.0.1-update.zip', 'jbm-hk10promaxplus-v0.0.1-ram.zip',
                 'its kind reads as jbm, not ram'),
                ('janus-hk10promaxplus-v0.0.1-ram.zip', 'jbm-hk10promaxplus-v0.0.1-ram.zip',
                 'its program reads as janus, not jbm')):
            with self.subTest(had=had, name=name):
                for program in release.PROGRAMS:
                    self.make(program)
                self.swap(had, name, 'jbm' if had.startswith('jbm') else 'janusos')
                self.stops('%s: %s' % (re.escape(name), why), self.verify,
                           'jbm' if name.startswith('jbm') else 'janusos')

    def test_installed_program_as_the_one_for_ram(self):
        # The right kind and model, of a program that may write the flash
        m, f = self.row('janus')
        d = Path(release.firmware_dir(str(self.top), m, f))
        self.make()
        to = self.dist() / 'janus-hk10promaxplus-v0.0.1-ram.zip'
        subprocess.run(['node', package.MKPKG, '--ram', str(d / 'zephyr.bin'),
                        '--model', m['name'], '-o', str(to)], check=True, capture_output=True)
        self.sum_again()
        why = self.stops('its version reads as 0.0.1, not 0.0.1.ram', self.verify)
        self.assertIn('its zephyr.bin is not the one built', why)

    def test_does_not_fit(self):
        self.firmware(*self.row('jbm'), size=9000, slot=8192)
        self.make('jbm')
        self.stops('its zephyr.bin of 9000 bytes does not fit its partition of 8192', self.verify,
                   'jbm')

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
                                 ('janus', 'JANUS_LINK_TEST_PEER="00:00:5E:00:53:AF"'),
                                 ('jbm', 'JANUS_LINK_TEST_PEER="00:00:5E:00:53:AF"'),
                                 ('jbm', 'FLASH_NAND_BBM_MAKE_TABLE=y'),
                                 ('jbm-debug', 'FLASH_NAND_BBM_MAKE_TABLE=y'),
                                 ('janus-ram', 'FLASH_NAND_BBM_MAKE_TABLE=y'),
                                 ('janus-ram', 'SHELL=y'), ('janus-ram', 'JANUS_BENCH_SUPPLY=y'),
                                 ('janus-ram', 'JANUS_LINK_TEST_ANSWER=y'),
                                 ('janus-ram', 'JANUS_PULSE_RECORD=y'),
                                 ('janus-trace', 'JANUS_PULSE_RECORD=y'),
                                 ('janus-ram', 'JANUS_LINK_TEST_PEER="00:00:5E:00:53:AF"'),
                                 ('janus-ram', 'JANUS_RAM_TEST_LEASE_S=300'),
                                 ('janus-ram', 'JANUS_RAM_TEST_LIFE_S=3600'),
                                 ('janus-ram', 'JANUS_RAM_TEST_FAULT_CRASH=y'),
                                 ('janus', 'JANUS_RAM_IMAGE=y'),
                                 ('janus-trace', 'JANUS_RAM_IMAGE=y'),
                                 ('jbm', 'JANUS_RAM_IMAGE=y'), ('jbm-debug', 'JANUS_RAM_IMAGE=y'),
                                 ('jbm', 'TEST_RANDOM_GENERATOR=y')):
            with self.subTest(firmware=firmware, option=option):
                m, f = self.row(firmware)
                self.firmware(m, f, more='CONFIG_%s\n' % option)
                program = release.program_of(f)
                self.make(program)
                self.stops('%s for hk10promaxplus: CONFIG_%s' % (firmware, option), self.verify,
                           program)
                self.firmware(m, f)

    def test_every_jbm_loads_into_ram(self):
        for firmware in ('jbm', 'jbm-debug'):
            with self.subTest(firmware=firmware):
                m, f = self.row(firmware)
                self.firmware(m, f, without='JBM_RAM_LOAD')
                self.make('jbm')
                self.stops('%s for hk10promaxplus: CONFIG_JBM_RAM_LOAD is not set, not y'
                           % firmware, self.verify, 'jbm')
                self.firmware(m, f)

    def test_not_made_for_ram(self):
        self.firmware(*self.row('janus-ram'), without='JANUS_RAM_IMAGE')
        self.make()
        self.stops('janus-ram for hk10promaxplus: CONFIG_JANUS_RAM_IMAGE is not set, not y',
                   self.verify)

    def test_not_the_variant_it_says(self):
        m, f = self.row('janus-trace')
        d = self.firmware(m, f)
        text = (d / 'config').read_text().replace('CONFIG_JANUS_USAGE=y\n', '')
        self.assertEqual(verify.rules(f, m, verify.config(text)),
                         ['CONFIG_JANUS_USAGE is not set, not y'])

    def test_configured_for_another_watch(self):
        plus, ultra = self.t['models']
        for f in self.t['firmware']:
            with self.subTest(firmware=f['name']):
                c = verify.config((self.firmware(plus, f) / 'config').read_text())
                self.assertEqual(verify.rules(f, plus, c), [])
                wrong = ['CONFIG_BOARD_TARGET is "hk10promax/sf32lb525uc6/plus", '
                         'not "hk10promax/sf32lb525uc6/ultra3"']
                if f['app'] == 'main':
                    wrong.append('CONFIG_JANUS_MODEL is "hk10promaxplus", not "hk10ultra3"')
                self.assertEqual(verify.rules(f, ultra, c), wrong)

    def test_program_that_does_not_know_the_watch(self):
        # A JBM from before the ULTRA3, built for its board: it would install nothing there
        for firmware in ('jbm', 'jbm-debug'):
            with self.subTest(firmware=firmware):
                m, f = self.row(firmware, 1)
                self.firmware(m, f, knows=['hk10promax', 'hk10promaxplus'])
                self.make('jbm')
                self.stops('%s for hk10ultra3: the program does not know this watch' % firmware,
                           self.verify, 'jbm')
                self.firmware(m, f)
        # A JanusOS says which one it is for, and a package of it is made for no other
        for firmware in ('janus', 'janus-trace', 'janus-ram'):
            with self.subTest(firmware=firmware):
                m, f = self.row(firmware, 1)
                self.firmware(m, f, knows=['hk10promaxplus'])
                self.stops('is built for the model hk10promaxplus, not hk10ultra3', self.make)
                self.firmware(m, f, knows=[])
                self.make()
                self.stops('%s for hk10ultra3: the program does not know this watch' % firmware,
                           self.verify)
                self.firmware(m, f)


# What publish.sh asks of gh, played on a directory: state is "true" for a draft, up/ its files
GH = '''#!/usr/bin/env bash
echo "$1 $2 $3" >> "$FAKE/log"
echo "$*" >> "$FAKE/whole"
case "$1 $2" in
"release view")
	[[ ! -e $FAKE/down ]] || { echo "error connecting to api.github.com" >&2; exit 1; }
	[[ -e $FAKE/state ]] || { echo "release not found" >&2; exit 1; }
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
        self.files_of('janusos-v0.0.2')
        (self.top / 'r' / 'notes.md').write_text('Take the files of your watch.')
        self.fake = self.top / 'fake'
        self.fake.mkdir()
        (self.fake / 'gh').write_text(GH)
        (self.fake / 'gh').chmod(0o755)

    def files_of(self, tag):
        dist = self.top / 'r' / 'dist'
        for p in dist.iterdir():
            p.unlink()
        for n in ('NOTICE', 'symbols-%s.tar.xz' % tag):
            (dist / n).write_text(n)
        package.write_sums(str(dist))

    def publish(self, *args, **more):
        env = dict(os.environ, FAKE=str(self.fake),
                   PATH='%s:%s' % (self.fake, os.environ['PATH']), **more)
        return subprocess.run([os.path.join(release.HERE, 'publish.sh'), *args,
                               str(self.top / 'r')], env=env, capture_output=True, text=True)

    def calls(self):
        log = self.fake / 'log'
        return log.read_text().split('\n')[:-1] if log.exists() else []

    def state(self):
        return (self.fake / 'state').read_text().strip()

    def test_list(self):
        r = self.publish('--list', 'janusos-v0.0.2')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('would have 3 files', r.stdout)
        self.assertIn('symbols-janusos-v0.0.2.tar.xz', r.stdout)
        self.assertIn('"JanusOS 0.0.2"', r.stdout)
        self.assertIn('gh release edit janusos-v0.0.2 --draft=false --latest\n', r.stdout)
        self.assertEqual(self.calls(), [])

    def test_stops_at_a_draft(self):
        # The command for its owner: JBM is never GitHub's latest, JanusOS is, neither by silence
        for tag, title, latest in (('jbm-v0.0.2', 'Janus Boot Manager 0.0.2', '--latest=false'),
                                   ('janusos-v0.0.2', 'JanusOS 0.0.2', '--latest')):
            with self.subTest(tag=tag):
                self.files_of(tag)
                shutil.rmtree(self.fake / 'up', ignore_errors=True)
                for name in ('log', 'whole', 'state'):
                    (self.fake / name).unlink(missing_ok=True)
                r = self.publish(tag, GH_REPO='an/owner')
                self.assertEqual(r.returncode, 0, r.stderr)
                self.assertEqual(self.state(), 'true')
                self.assertEqual(self.calls(), ['release view ' + tag, 'release create ' + tag,
                                                'release view ' + tag, 'release view ' + tag])
                self.assertEqual(len(list((self.fake / 'up').iterdir())), 3)
                self.assertIn('release create %s --draft --verify-tag --title %s ' % (tag, title),
                              (self.fake / 'whole').read_text())
                self.assertEqual(r.stdout.split('\n')[-2].strip(), 'gh release edit %s --repo '
                                 'an/owner --draft=false %s' % (tag, latest))

    def test_not_a_program_s_tag(self):
        for tag in ('v0.0.2', 'janus-v0.0.2', 'jbm-0.0.2', 'jbm-v0.0.2-rc1'):
            r = self.publish(tag)
            self.assertEqual(r.returncode, 1)
            self.assertIn('is not of the form', r.stdout)
        self.assertEqual(self.calls(), [])

    def test_files_of_another_release(self):
        for tag in ('jbm-v0.0.2', 'janusos-v0.0.3'):
            r = self.publish(tag)
            self.assertEqual(r.returncode, 1)
            self.assertIn('has not the files of ' + tag, r.stdout)
        self.assertEqual(self.calls(), [])

    def test_draft_left_over(self):
        (self.fake / 'state').write_text('true')
        (self.fake / 'up').mkdir()
        (self.fake / 'up' / 'old').write_text('of the run before')
        self.assertEqual(self.publish('janusos-v0.0.2').returncode, 0)
        self.assertEqual(self.calls()[1:3], ['release delete janusos-v0.0.2',
                                             'release create janusos-v0.0.2'])
        self.assertEqual(self.state(), 'true')
        self.assertEqual(len(list((self.fake / 'up').iterdir())), 3)

    def test_github_does_not_answer(self):
        # There may be a release: a second draft beside it would be made public in its place
        (self.fake / 'state').write_text('true')
        (self.fake / 'down').write_text('')
        r = self.publish('janusos-v0.0.2')
        self.assertEqual(r.returncode, 1)
        self.assertIn('error connecting', r.stdout)
        self.assertIn('nothing was done', r.stdout)
        self.assertEqual(self.calls(), ['release view janusos-v0.0.2'])

    def test_public_already(self):
        (self.fake / 'state').write_text('false')
        r = self.publish('janusos-v0.0.2')
        self.assertEqual(r.returncode, 1)
        self.assertIn('is public already', r.stdout)
        self.assertEqual(self.calls(), ['release view janusos-v0.0.2'])

    def test_not_up_whole(self):
        (self.fake / 'spoil').write_text('')
        r = self.publish('janusos-v0.0.2')
        self.assertEqual(r.returncode, 1)
        self.assertIn('do not publish the draft', r.stdout)
        self.assertNotIn('--draft=false', r.stdout)
        self.assertEqual(self.state(), 'true')

    def test_changed_since(self):
        (self.top / 'r' / 'dist' / 'NOTICE').write_text('another')
        self.assertEqual(self.publish('janusos-v0.0.2').returncode, 1)
        self.assertEqual(self.calls(), [])


class Deployed(Quiet):
    """Which page is out, of an API that answers what each test gives it."""

    OLD, NEW = 'a' * 40, 'b' * 40

    def setUp(self):
        super().setUp()
        test = self
        self.answers, self.asked = {}, []

        class Api(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                event = re.search('event=([a-z_]+)|/commits/', self.path).group(1) or 'commit'
                test.asked.append((event, self.path, self.headers['Authorization']))
                status, body = test.answers[event]
                body = body if isinstance(body, bytes) else json.dumps(body).encode()
                self.send_response(status)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *_):
                pass

        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Api)
        threading.Thread(target=server.serve_forever, args=(0.01,), daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        self.api = 'http://127.0.0.1:%d/repos/x' % server.server_port
        self.runs(push=[self.run_of(self.OLD, 1)], workflow_dispatch=[])

    def run_of(self, sha, day, event='push', **more):
        return dict({'head_sha': sha, 'event': event, 'head_branch': 'main',
                     'conclusion': 'success', 'created_at': '2027-01-%02dT00:00:00Z' % day}, **more)

    def runs(self, **runs):
        for event, found in runs.items():
            self.answers[event] = 200, {'total_count': len(found), 'workflow_runs': found}

    def commit(self, **kw):
        return deployed.commit(self.api, pause=0, **kw)

    def test_the_newest_that_went_well(self):
        self.assertEqual(self.commit(), self.OLD)
        by_hand = self.run_of(self.NEW, 2, 'workflow_dispatch')
        self.runs(workflow_dispatch=[by_hand])
        self.assertEqual(self.commit(token='t'), self.NEW)
        self.runs(workflow_dispatch=[dict(by_hand, created_at='2026-12-31T00:00:00Z')])
        self.assertEqual(self.commit(), self.OLD)
        for event, path, token in self.asked:
            self.assertIn('/actions/workflows/pages.yml/runs?branch=main&', path)
            self.assertIn('status=success', path)
        self.assertEqual([t for _, _, t in self.asked], [None] * 2 + ['Bearer t'] * 2 + [None] * 2)

    def test_none(self):
        self.runs(push=[])
        self.stops('no run of pages.yml for the main of Janus-WebOTA has gone well', self.commit)
        # Nor one that was not asked for
        for more in ({'conclusion': 'failure'}, {'conclusion': None}, {'head_branch': 'next'},
                     {'event': 'schedule'}, {'head_sha': 'main'}, {'head_sha': 'a' * 7},
                     {'head_sha': None}, {'created_at': None}):
            with self.subTest(more=more):
                self.runs(push=[dict(self.run_of(self.NEW, 3), **more)])
                self.stops('has gone well', self.commit)

    def test_no_answer(self):
        # What the first says is not enough: the second may have a newer one
        for answer, why, times in (
                ((404, {}), 'HTTP 404', 1), ((403, {}), 'HTTP 403', 1),
                ((502, {}), 'HTTP 502', deployed.TRIES), ((200, b'<html>'), 'Expecting value',
                                                          deployed.TRIES),
                ((200, {'message': 'no'}), 'no list of runs', 1),
                ((200, []), 'no list of runs', 1)):
            with self.subTest(answer=answer):
                self.asked.clear()
                self.answers['workflow_dispatch'] = answer
                self.stops('which page is out is not known: .*' + why, self.commit)
                self.assertEqual(len(self.asked), 1 + times)

    def main(self, rehearse='', event='push'):
        """What the workflow's step does: its exit status, and what it leaves for other jobs."""
        out, real, by_hand = self.top / 'output', deployed.commit, deployed.rehearsed
        out.write_text('')
        with mock.patch.object(sys, 'argv', ['deployed.py', '--rehearse', rehearse, '--github',
                                             str(out)]), \
                mock.patch.dict(os.environ, GITHUB_EVENT_NAME=event), \
                mock.patch.object(deployed, 'commit', lambda **kw: real(self.api, pause=0, **kw)), \
                mock.patch.object(deployed, 'rehearsed',
                                  lambda ref, **kw: by_hand(ref, self.api, pause=0, **kw)), \
                contextlib.redirect_stdout(io.StringIO()), \
                contextlib.redirect_stderr(io.StringIO()):
            try:
                release.main(deployed.main)
                status = 0
            except SystemExit as e:
                status = e.code
        return status, out.read_text()

    def test_step(self):
        self.assertEqual(self.main(), (0, 'webota=%s\n' % self.OLD))
        self.answers['push'] = 500, {}
        status, left = self.main()
        self.assertNotIn(status, (0, None))
        self.assertEqual(left, '')

    def test_rehearsed_with_another(self):
        self.answers['commit'] = 200, {'sha': self.NEW}
        self.assertEqual(self.main('dev/next', 'workflow_dispatch'), (0, 'webota=%s\n' % self.NEW))
        # One path, whatever is in the name; and nobody was asked which page is out
        self.assertEqual([(e, p) for e, p, _ in self.asked],
                         [('commit', '/repos/x/commits/dev%2Fnext')])
        # By hand without one it is the page that is out
        self.assertEqual(self.main('', 'workflow_dispatch'), (0, 'webota=%s\n' % self.OLD))

    def test_a_release_takes_the_page_that_is_out(self):
        self.answers['commit'] = 200, {'sha': self.NEW}
        for event in ('push', 'schedule', 'workflow_call', ''):
            with self.subTest(event=event):
                self.asked.clear()
                self.assertEqual(self.main(self.NEW, event), (0, 'webota=%s\n' % self.OLD))
                self.assertNotIn('commit', [e for e, _, _ in self.asked])
        # Nor is the other one taken where that is not known
        self.answers['push'] = 500, {}
        status, left = self.main(self.NEW, 'push')
        self.assertNotIn(status, (0, None))
        self.assertEqual(left, '')

    def test_nothing_to_rehearse_with(self):
        # The page that is out is not taken for one that was asked for
        for answer in ((404, {}), (422, {}), (502, {}), (200, {}), (200, []), (200, {'sha': 'main'})):
            with self.subTest(answer=answer):
                self.answers['commit'] = answer
                status, left = self.main('nowhere', 'workflow_dispatch')
                self.assertNotIn(status, (0, None))
                self.assertEqual(left, '')


class Workflows(unittest.TestCase):
    """What the workflows ask of the scripts, as far as it can be told without a build."""

    def test_one_page_for_a_release(self):
        text = Path(ROOT, '.github', 'workflows', 'release.yml').read_text()
        self.assertIn('      webota: ${{ steps.page.outputs.webota }}\n', text)
        self.assertRegex(text, r'- id: page\n(?: .*\n)*?        run: python3 -I '
                               r'tools/release/deployed.py --rehearse "\$REHEARSE" '
                               r'--github "\$GITHUB_OUTPUT"\n')
        # What is put in by hand goes there alone, and only from a run started by hand
        self.assertEqual(re.findall(r'.*inputs\.webota.*', text),
                         ["          REHEARSE: ${{ github.event_name == 'workflow_dispatch' && "
                          "inputs.webota || '' }}"])
        # Whatever takes the page takes that one: main would be a page nobody has
        found = re.findall(r'^ +repository: JanusOS-Project/Janus-WebOTA\n +ref: (.*)$'
                           r'|^ +webota: (?!\$\{\{ steps)(.*)$', text, re.M)
        self.assertTrue(found)
        self.assertEqual({a or b for a, b in found}, {'${{ needs.prepare.outputs.webota }}'})

    def words(self, tags=('v0.0.1', 'jbm-v0.0.2', 'janusos-v0.0.2'), says=None, status=0,
              there=True):
        """What the step of e2e.yml with the page's words does, its status and output: in a checkout
        without tags, of a repository with these, with a page that says it looked at these."""
        text = Path(ROOT, '.github', 'workflows', 'e2e.yml').read_text()
        step = re.search(r'- name: Whether the page knows every sentence of JBM\n'
                         r'(?: .*\n)*?        run: \|\n((?:          .*\n)+)', text).group(1)
        with tempfile.TemporaryDirectory() as top:
            def git(*args):
                subprocess.run(['git', '-C', top, *args], env=GIT, check=True, capture_output=True)
            git('init', '-q', '-b', 'main', 'from')
            git('-C', 'from', 'commit', '-q', '--allow-empty', '-m', 'one')
            for tag in tags:
                git('-C', 'from', 'tag', '-a', '-m', tag, tag)
            git('clone', '-q', '--no-tags', 'from', 'here')
            ci = Path(top, 'here', 'build', 'webota', '.github', 'ci.sh')
            ci.parent.mkdir(parents=True)
            says = ('the checkout', 'v0.0.1', 'jbm-v0.0.2') if says is None else says
            ci.write_text('#!/bin/sh\n[ "$1" = words ] && [ -d "$JANUS_OS/.git" ] || exit 9\n' +
                          ''.join("echo '# %s: 96 sentences'\n" % s for s in says) +
                          'exit %d\n' % status)
            ci.chmod(0o755)
            # As GitHub runs a step that says bash
            r = subprocess.run(['bash', '--noprofile', '--norc', '-eo', 'pipefail', '-c',
                                re.sub('(?m)^          ', '', step)], cwd=Path(top, 'here'),
                               env=dict(GIT, TAGS_FROM=str(Path(top, 'from' if there else 'no'))),
                               capture_output=True, text=True)
        return r.returncode, r.stdout + r.stderr

    def test_words_of_every_release(self):
        status, said = self.words()
        self.assertEqual(status, 0, said)
        for given, why in (
                ({'there': False}, 'does not appear to be a git repository'),
                ({'tags': ()}, 'no tag of a release of JBM came from'),
                ({'tags': ('janusos-v0.0.2',)}, 'no tag of a release of JBM came from'),
                # As it does where it cannot read the tags, or nothing at all
                ({'says': ('the checkout',)}, 'not looked at: jbm-v0.0.2'),
                ({'says': ('the checkout', 'jbm-v0.0.2')}, 'not looked at: v0.0.1'),
                ({'says': ('v0.0.1', 'jbm-v0.0.2')}, 'not looked at: the checkout'),
                ({'says': ()}, 'not looked at: the checkout'),
                ({'status': 1}, ''), ({'status': 2, 'says': ()}, '')):
            with self.subTest(given=given):
                status, said = self.words(**given)
                self.assertNotEqual(status, 0, said)
                self.assertIn(why, said)

    def test_no_draft_without_every_cut(self):
        text = Path(ROOT, '.github', 'workflows', 'release.yml').read_text()
        jobs = dict(re.findall(r'^  ([a-z0-9]+):\n((?:    .*\n|\n|  #.*\n)+)', text, re.M))
        self.assertIn('      cases: long\n', jobs['e2e'])
        needs = re.search(r'^    needs: \[(.*)\]$', jobs['publish'], re.M).group(1).split(', ')
        self.assertLessEqual({'prepare', 'verify', 'e2e'}, set(needs))
        # These would let it run after a job that failed
        self.assertNotRegex(jobs['publish'], r'always\(|cancelled\(|failure\(')

    def e2e(self, *args):
        # Nothing it needs is there, so it stops at that at the latest
        env = {k: v for k, v in os.environ.items()
               if k not in ('JANUS_BUMBLE_PYTHON', 'JANUS_WEBOTA', 'SIFLI02_KEYS')}
        r = subprocess.run([os.path.join(ROOT, '.github', 'ci.sh'), 'e2e', *args], env=env,
                           capture_output=True, text=True)
        return r.returncode, r.stdout + r.stderr

    def test_parts_of_the_life_of_a_watch(self):
        for args in ((), ('quick',), ('quick', '1/1'), ('long', '1/8'), ('long', '8/8')):
            status, said = self.e2e(*args)
            self.assertNotEqual(status, 0)
            self.assertIn('JANUS_BUMBLE_PYTHON', said, args)
        # A part too many would pass with the cases of no part run
        for part in ('0/8', '9/8', '8', '1/0', 'all', ''):
            status, said = self.e2e('long', part)
            self.assertEqual(status, 2, said)
            self.assertIn("'%s' is no PART/PARTS" % part, said)
        status, said = self.e2e('lnog')
        self.assertEqual(status, 2, said)
        self.assertIn("'lnog' is not quick or long", said)


class Notice(Quiet):
    def setUp(self):
        super().setUp()
        self.notices = json.loads(Path(package.NOTICES).read_text())

    def test_each_part(self):
        for program, title in (('jbm', 'Janus Boot Manager 0.0.1'), ('janusos', 'JanusOS 0.0.1')):
            text = package.notice(program, '0.0.1', 'abc', ['zephyr', 'modules/lib/gui/lvgl'],
                                  self.notices)
            self.assertEqual(text.split('\n')[0], title)
            # Of both, and it says so
            self.assertIn('The list is of both', text)
            for n in self.notices:
                self.assertIn(n['name'], text)
        for words in ('GNU GENERAL PUBLIC LICENSE', 'SIL OPEN FONT LICENSE', 'Mozilla Public',
                      'Apache License', 'UNICODE LICENSE', 'its repository at commit abc'):
            self.assertIn(words, text)
        # Each text once
        self.assertEqual(text.count('SIL OPEN FONT LICENSE Version 1.1 - 26'), 2)

    def test_none_left_out(self):
        self.stops('says nothing of modules/lib/new',
                   package.notice, 'jbm', '0.0.1', 'abc', ['zephyr', 'modules/lib/new'],
                   self.notices)
        fonts = {str(p.parent.relative_to(ROOT)) for p in Path(ROOT, 'assets').rglob('*.ttf')}
        self.assertEqual(fonts, {n['assets'] for n in self.notices if 'assets' in n})


class Install(Quiet):
    def test_regions(self):
        text = ('[00:00:00.010] <inf> jbm: region code-a: 0x3c0000 bytes at 0x6c0000\n'
                '[00:00:00.010] <inf> jbm: region sys: 0x2000000 bytes at 0xe80000\n')
        self.assertEqual(install.regions(text), {'code-a': (0x6c0000, 0x3c0000),
                                                 'sys': (0xe80000, 0x2000000)})

    def tried(self, program, given, partners):
        """What with_partners() does, in order."""
        did = []

        def note(what, result=None):
            def call(*args, **_):
                did.append((what, *(a for a in args if isinstance(a, str) and '/' not in a)))
                return result
            return call

        with mock.patch.multiple(install, install=note('install', ('flash', {})),
                                 install_and_start=note('start')), \
                mock.patch.object(install.os, 'unlink'):
            install.with_partners(program, 'JBM', 'JANUS', given, partners, str(self.top),
                                  say=self.say)
        return did

    def test_janusos_with_every_jbm(self):
        self.assertEqual(self.tried('janusos', [('a.zip', '/a'), ('b.zip', '/b')],
                                    {'jbm@jbm-v0.0.2': 'last', 'jbm@v0.0.1': 'oldest'}),
                         [(what, jbm, *more) for jbm in ('JBM', 'last', 'oldest')
                          for what, *more in (('install', 'a.zip'), ('install', 'b.zip'),
                                              ('start', 'JANUS'))])

    def test_packages_side_by_side(self):
        # Each waits for the others to be in
        both = threading.Barrier(3, timeout=20)

        def install_one(jbm, name, program, sys_img, out, say):
            say('begins ' + name, flush=True)
            both.wait()
            say('ends ' + name, flush=True)
            return self.top / name, {}

        given = [(n, '/' + n) for n in ('a', 'b', 'c')]
        for n, _ in given:
            (self.top / n).touch()
        with mock.patch.object(install, 'install', install_one):
            install.install_each('JBM', given, str(self.top), self.say)
        self.assertEqual(self.said, ['%s %s' % (w, n) for n in 'abc' for w in ('begins', 'ends')])
        self.assertEqual(list(self.top.iterdir()), [])
        with mock.patch.object(install, 'install', side_effect=Stop('b does not go in')):
            self.stops('b does not go in', install.install_each, 'JBM', given, str(self.top))

    def test_jbm_with_the_janusos_there_is(self):
        self.assertEqual(self.tried('jbm', [], {'janusos@v0.0.1': 'old', 'jbm@v0.0.1': 'before'}),
                         [('start', 'JBM', 'JANUS'), ('start', 'JBM', 'old'),
                          # Installed by the JBM there was, started again by the new one
                          ('start', 'before', 'old', 'JBM')])

    def test_not_without_what_was_released(self):
        t = dict(release.table(), needs={'jbm': '0.0.1'})
        verify.partners('jbm', ['janusos@v0.0.1', 'jbm@v0.0.1'], t)
        verify.partners('janusos', ['jbm@jbm-v0.0.9', 'jbm@v0.0.1'], t)
        for program, names, why in (
                ('jbm', [], 'a released janusos and jbm'),
                ('jbm', ['jbm@v0.0.1'], 'a released janusos'),
                ('jbm', ['janusos@v0.0.1'], 'a released jbm'),
                ('janusos', [], 'a released jbm 0.0.1'),
                ('janusos', ['jbm@jbm-v0.0.9'], 'a released jbm 0.0.1'),
                ('janusos', ['janusos@v0.0.1'], 'a released jbm 0.0.1')):
            with self.subTest(program=program, names=names):
                self.stops(why + ':', verify.partners, program, names, t)
        # This commit's own JBM is tried in any case
        verify.partners('janusos', [], dict(t, needs={'jbm': release.number('jbm')}))
        # Said before anything is looked at
        given = ['verify.py', '--program', 'jbm', '--jbm', 'a', '--janus', 'b', '--out',
                 str(self.top)]
        with mock.patch.object(sys, 'argv', [*given, '--webota', 'c']):
            self.stops('a released janusos and jbm:', verify.main)
        # Nor without the page that is out
        said = io.StringIO()
        with mock.patch.object(sys, 'argv', given), contextlib.redirect_stderr(said), \
                self.assertRaises(SystemExit):
            verify.main()
        self.assertIn('--webota', said.getvalue())

    # What the programs say of themselves from the install on
    FIRST = 'boot: on trial, /user left alone\nsvc: ready at 1\ngui: started at 2\n' \
            'boot: confirmed slot A in the boot record\nboot: /user ready\n'
    AGAIN = 'jbm: Janus Boot Manager 0.0.2\njbm: record: A confirmed, B empty\n' \
            'jbm: starting JanusOS A, try 1 of 3\n'
    SECOND = 'boot: confirmed, slot A\nsvc: ready at 1\ngui: started at 2\n' \
             'shot: a.png, 47573 lit pixels\n'

    def bridge(self, program, script):
        """A build directory whose bridge does this."""
        bridge = self.top / program / 'bridge' / 'janus_bridge'
        bridge.parent.mkdir(parents=True, exist_ok=True)
        bridge.write_text('#!/bin/sh\n' + script)
        bridge.chmod(0o755)
        return str(self.top / program)

    def life(self, first=FIRST, again=AGAIN, second=SECOND, status=77, then=True):
        """An install by one JBM, the starts after it with another in its place, or the same."""
        janus = self.bridge('janus', "case \"$*\" in\n*--script*) printf '%s' ;;\n"
                                     "*) printf '%s' ;;\nesac\n" % (first, second))
        (Path(janus) / partner.PACKAGE).touch()
        starts = self.bridge('new' if then else 'old', "printf '%s'\nexit %d\n" % (again, status))
        old = self.bridge('old', 'exit 1\n') if then else starts
        flash = self.top / 'flash'
        flash.touch()
        with mock.patch.multiple(install, install=mock.DEFAULT, taken_over=mock.DEFAULT) as fake:
            fake['install'].return_value = str(flash), {}
            install.install_and_start(old, janus, str(self.top), starts if then else None,
                                      say=self.say)
            fake['taken_over'].assert_called_once_with(old, str(flash), {})
            self.assertEqual(fake['install'].call_args.args[0], old)
        self.assertFalse(flash.exists())

    def test_started_again(self):
        self.life()
        self.life(then=False)
        janus, jbm = 'JanusOS does not come up on what JBM installed', 'JBM does not start'
        for change, why in (
                ({'first': self.FIRST.replace('on trial', 'no ftab')}, janus),
                ({'first': self.FIRST.replace('confirmed slot A', 'not confirmed')}, janus),
                ({'first': 'cannot mount it\n' + self.FIRST}, janus),
                ({'again': self.AGAIN.replace('confirmed', 'verified')}, jbm),
                ({'again': self.AGAIN.replace('starting', 'checking')}, jbm),
                ({'status': 0}, 'JBM beside JanusOS fails \\(0\\)'),
                ({'second': self.SECOND.replace('confirmed', 'on trial')}, janus),
                ({'second': self.SECOND.replace('47573', '0')}, janus)):
            with self.subTest(change=change):
                self.stops(why, self.life, **change)


if __name__ == '__main__':
    unittest.main()
