#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JBM started over and over on one flash file, as a watch starts it: this plays the watch's boot
# loader and JBM's trampoline between the starts, each of which is a QEMU of its own
# (ports/mps2/bridge, --no-reboot). What runs next is decided as the watch decides it:
#
#   - JBM exited for a new JBM on trial (boot/trial.c, status 78): the program of the slot it
#     named, told by the handoff that it is that slot's
#   - the board reset, or the power went: the program of the slot the tables on the flash run, the
#     backup if it and its state read, else the one at 0x0 (vendor_watch.py)
#
# What the watch keeps over a reset is in FLASH.reg: the boot state's word, the RTC's backup
# register, then the handoff's two words, the SRAM (jbm/boards/mps2_chain.overlay). When the power
# goes all of it goes. A program that never read its handoff leaves it to the one started next,
# which tells that it is not that slot's: on the watch by its own bytes, here, where the program is
# not in the flash, by one more word written before each start, the place of the slot it is of
# (jbm/guard/own.c).
#
# The boot loader does not look at the ECC, JBM does: a backup table whose last page, its state's, a
# cut tore is none to JBM, and may still be the one the watch boots by. So it is here: a page torn
# keeps its first half. Where a cut may leave the watch booting by either table, the tests of the
# takeover try both (outcomes()). A block that went bad is read where sifli_bbm's table has it, as
# the boot loader reads it.
#
# Nothing writes the table at 0x0: after each start, of any test, its block is to be what it was.
#
# The slots' bytes are made up, as is the JBM an update sends; the programs that run are ELFs, one
# for each slot, and may be of different versions, one that knows nothing of the retained memory
# or the handoff too: built for mps2/an521/cpu0/janus, with mps2_chain.conf and .overlay
# (jbm/boards/) to count its starts and to know its trial.
#
#   boot_chain.py --bridge EXE --program A=ELF [--program B=ELF] [--stalled ELF]
#                 [--early-fault ELF] [--early-spin ELF] [--unserving ELF] --flash FLASH
#                 [--from FILE] [--out DIR] [--tables DIR] [--record OFF]
#                 [--jbm-slots OFF_A,OFF_B,SIZE] COMMAND
#
# --program B is A's by default. --stalled is a JBM that hangs before it is up
# (CONFIG_JBM_TEST_STALL), --early-fault and --early-spin are ones that end as soon as their start is
# counted (CONFIG_JBM_TEST_EARLY_FAULT, CONFIG_JBM_TEST_EARLY_SPIN). --unserving is a JBM for the
# ULTRA3 only, on whose screen a Pro Max shows nothing (CONFIG_JBM_SERVES_PROMAX off). --from is a
# flash file, with its .reg, copied to FLASH first. Each start
# writes a log of its own into --out, FLASH.logs by default: NN-SLOT.log. --tables is the build
# directory with tools/gen_ftab.py's tables, for take. --record is where the boot record is, and
# --jbm-slots JBM's slots, the watch's layout's by default. Commands:
#
#   take            FLASH made a watch JBM has just taken over, from the menu's install: the backup
#                   table runs slot A, recorded confirmed. Its program A is to be able to take one
#                   over
#   take_old_a, take_old_b
#                   FLASH made one that a JBM from before 0.0.1 took over, its slots in the old places
#                   (boot/layout.h), which --jbm-slots is to say, with the record and the device info
#                   of --from, a watch of take's. Its slot A runs, and has the only JBM; or slot B,
#                   where an update put one
#   run [SCRIPT [STARTS]]
#                   start it by the boot loader with the bridge's SCRIPT, menu.bridge by default,
#                   and go on with what each start leaves, with menu.bridge, until one stays up or
#                   starts JanusOS; at most STARTS, 10 by default
#   state           what the tables, the record and FLASH.reg say, nothing started
#
# or one of the tests, on a watch taken over, FILE of --from, but for the last ones, on watches JBM
# was just put on. Those up to torn_back, table_lost_*, mend* and self_wrong are as well for a watch in
# the old places, and for one that slot B runs, there or not: they are told here for slot A, and have
# the two slots the other way round then.
#
#   self            an update of JBM into slot B: started on trial, confirmed, run by the backup
#                   table from then on; the table at 0x0 and slot A as they were; the next start,
#                   by the boot loader, is B's and writes nothing
#   self_back       then one into slot A, and the backup runs A again
#   self_cut_receive
#                   the power goes in each write and erase of receiving the update in turn, and
#                   once it is in, which gives it up: the boot loader starts a slot with a whole JBM
#                   the record has, 0x0 and slot A as they were, the starts after come up, an
#                   update goes in, and from a new JBM that hangs the watch goes back
#   self_twin       the update is the very JBM that runs, byte for byte, and its trial never comes:
#                   given up all the same, and another goes in
#   self_cut_trial  as self_cut_receive, in each write and erase of the trial's start: its
#                   confirmation and the switch of the backup table
#   trial_hangs     the new JBM hangs on trial: the watchdog resets it, the boot loader starts A,
#                   which gives B up, the tables as they were; another update goes in
#   trial_unserving the update is a JBM for another kind of watch, which would be confirmed before a
#                   dark screen: it restarts the watch by itself, its trial over, the tables as they
#                   were, and the boot loader starts A, which gives B up; the right one goes in
#   hangs_later     B hangs once it is confirmed: three starts counted, the fourth writes the
#                   backup table to run A before it brings anything up, the count cleared; A stays
#   hangs_alone     the same with no other JBM to go back to, slot A not what the record has or of
#                   B's version: nothing is written, and the log says why
#   back_cut        the power goes in turn in each write and erase of the way back hangs_later
#                   takes: the watch comes up, the backup table reads, and an update goes in
#   torn_update     the backup's state torn as it is switched to B, which the boot loader still
#                   starts, and left so, as after too many starts: B takes no update, which would
#                   go into the slot running, writes nothing, and its next start sets it right, slot
#                   A, which holds no whole JBM, made whole before
#   torn_back       B, with the backup's state torn, past the limit of starts that hung before
#                   they could set it right: the way back is to A all the same. The backup torn
#                   before its state, so that A runs, by 0x0: it is to B
#   take_cut_*      from a watch JBM was just put on: the power goes in each write and erase of the
#                   takeover in turn (jbm/jobs/include/jbm/jobs/takeover.h). After each the boot
#                   loader starts a whole JBM, which goes on with it to its end, and JBM is sound
#                   after: slot A the record's, confirmed and not given up, an update goes into slot
#                   B, from one there that hangs the watch goes back to A, and JanusOS goes in and
#                   starts. take_cut_a and _b are of a JBM put into the Pro Max's slot A or B, in the
#                   writes before the backup table's, plus_a and plus_b of the Pro Max+'s, ultra3_a and
#                   ultra3_b of the ULTRA3's; these with _table and _last after them in the backup
#                   table's, the first half and then its state and the record's last word
#   given_back      a flash chip JBM's driver does not know, only read: the restore confirmed in the
#                   menu writes nothing and restarts, and the next start, before it brings
#                   anything up, has the watch's own firmware run. On a model JBM knows and on one
#                   it does not, JBM in either slot; the backup table's block alone is written
#   given_back_cut  the power cut in each write and erase of that next start, on a chip JBM knows
#                   too: the table at 0x0, and every other block, as they were, and the boot loader
#                   starts the watch's own firmware, or JBM, which goes back all the same, the power
#                   cut in each write and erase of this second try again; and by the menu's
#                   restore
#   torn_vendor     a backup table that does not read, as the watch's own update may leave it, which
#                   the boot loader goes by or not: gone back from all the same, with the same cuts,
#                   and refused where JBM cannot be sure of the slot it is in, or an install was
#                   begun
#   torn_menu       the same with a chip JBM writes, by the menu's restore: it writes nothing and
#                   restarts, and the next start goes back, also if another client is let in between
#                   the two. What that start refuses the menu says
#   torn_pages      the backup table's block as a write of it that was cut can leave it, whoever
#                   wrote it and in whatever order its pages went in: erased, some of its pages
#                   there, the last of them torn or not, one page of a whole table or all of them
#                   not reading. Gone back from all the same
#   not_a_table     something else in that block, which the vendor keeps there on a watch JBM does not
#                   know: a boot loader, from the block's first page on or further on, whether its
#                   first page reads or not, and what else no write of a table leaves. Nothing is
#                   written, by the way back or by the menu's restore, and the log, the menu and the
#                   web page say why
#   no_page         nobody is ever allowed on a watch JBM installs nothing on, or a watch JBM installs
#                   on is restarted from the web page, and nobody is there after: three starts that wait
#                   for the page and restart, then the watch's own firmware runs
#   not_back        what the way back refuses, on such a chip: nothing is written, and the menu and
#                   the web page say why
#   no_table        a flash chip JBM's driver knows, without sifli_bbm's table: none is made, nothing
#                   erased, and the watch's own firmware is given back as on a chip only read
#   strange         a flash JBM writes, of a watch it does not know whose slots are where JBM and
#                   JanusOS have their own things on others: the restore all the same, and refused
#                   once the boot record says that an install was begun
#   not_offered     no restore in the menu of a watch taken over, nor where the chip does not tell
#                   its size
#   take_again_*    as take_cut_*, the power gone in each write of the backup table, and then in each
#                   write of the next start in turn, _1 to _3 a third of the first each
#   take_reset_*    a reset, which keeps what a power cut does not, in each write of the backup table
#                   and the last of the record; and in the same one start after start, until JBM's
#                   count of starts has it leave the table alone, come up and set it right after
#   take_bad_*      the backup table's block goes bad in the takeover, as it is erased or in one of
#                   its writes, and is swapped for a spare one: the takeover comes to its end by it
#   take_hangs_*    a takeover cut before the backup table is written, _1 and _2 at every other
#                   write each, then starts that do not come up: once anything was begun the way back
#                   writes nothing, before it the watch goes back to its own firmware; and a JBM that
#                   comes up goes on with it
#   table_lost_*    a watch taken over whose backup table is erased, torn in each of its pages or of
#                   a wrong state, by JBM of slot A or B: JBM starts, by 0x0 or it, and writes it
#   mend            an update into slot A cut, B running: B's next start puts itself into slot A,
#                   the power cut in each write and erase of that; the next update goes in
#   mend_torn       the same with the backup table torn after, but for the boot loader, which still
#                   goes by it: slot A is made whole before the table is written
#   mend_hangs      an update into slot A cut, and B hanging before it can put that right: it does
#                   not go back to that, and writes nothing. A new JBM that hangs on its trial in
#                   slot A: a reset is all it takes to be back in B's, no table written; and B puts
#                   itself into slot A
#   *_wrong*        a page of the backup table goes in wrong, a byte of it that counts, and the chip
#                   says that all is well: it is seen, the state, by which the boot loader takes the
#                   table, is not in after one of the table's, nothing of either is left, a whole
#                   program starts by the table at 0x0, and the next try comes to its end.
#                   take_wrong_* in the takeover, self_wrong as an update of JBM confirms itself,
#                   given_back_wrong in the way back, _menu_a and _b in the menu's restore, JBM in A
#                   or in B
#   old_unknown     a watch in the old places whose table at 0x0 runs slot B, which JBM does not know:
#                   nothing is installed nor written, by the first start, on trial, or the page's
#                   asking; nor by the way back, which has nothing to go back to
#   main_lost       the table at 0x0 does not read on a start: the slots are where the backup has them.
#                   Nothing goes in, JanusOS starts all the same, and a new JBM on trial leaves the
#                   table as it is. With neither table nothing is started, written or given up. There is
#                   no way back while it does not read
#   janus_cut       JanusOS installed over the older of two, which came up both: the power gone, or a
#                   reset, in each write and erase of it. JBM starts as ever, and JanusOS from the
#                   other slot as long as /sys is what that one came with, else JBM's menu comes up;
#                   never what was cut. The next install goes in and starts. No table and no slot of
#                   JBM's is written
#   old_kept        a watch in the old places whose backup table is not there, torn, or runs what is no
#                   slot of JBM's, with its boot record or an empty one: never the watch's own
#                   firmware's again, by the menu or by the way back, nor taken over anew. The backup
#                   runs JBM again after one start, and then an update goes in, the way back works, and
#                   JanusOS is installed and starts
#   stay_*_model, stay_*_flash
#                   a watch JBM installs nothing on, for its model or for its flash, which is only read,
#                   once a client was allowed there: JBM stays, by a bit beside the count
#                   (jbm/start/fallback.h), and goes back all the same if it does not come up:
#     stay_wait     nobody comes: it waits past several CONFIG_JBM_PAGE_WAIT_S, restarts no more and
#                   writes nothing. It hangs, and is reset twice as it waits: back, and the bit gone
#     stay_client   a client let in after two such starts, and gone again: it takes three more until it
#                   goes back
#     stay_off      restarted from the menu, ten times in a row, and powering off refused before every
#                   other one: still JBM
#     stay_ram      a program started from RAM that resets the watch, five times: still JBM
#     stay_cut      the power gone, and the bit with it: as a watch on which nobody was ever allowed
#     stay_restore  the restore confirmed in the menu gives the watch back, and the bit is gone
#     stay_wait_unserving
#                   the same of a watch JBM knows by its name but is not for
#   stay_not        the bit found on a watch JBM installs on, or has taken over: no effect, and cleared,
#                   by a start that waits for the page and by one that starts JanusOS; and none is set
#   early_fault, early_spin
#                   a JBM just put on that crashes, or spins with interrupts locked, as soon as its start
#                   is counted: the watch's own firmware is back, in either slot, and with that bit too
#   unserving       a JBM just put on a watch of another kind, which it knows by its name, in either
#                   slot: no package is taken and nothing written, the menu and the web page say why,
#                   the charger is left as it was, powering off is refused, and the watch's own
#                   firmware is back by the menu and after three starts that do not come up
#   ram             a program loaded into RAM from the menu and started, on every kind of watch JBM
#                   may be on: taken over or not, one it does not know, a flash only read or that
#                   does not read; off the charger with the battery empty, twice in a row, and after a
#                   backup. Nothing is written, and none of JBM's starts is counted any more; the
#                   next start is as before
#   off             who may be powered off: a watch of a model JBM knows, and one taken over for certain,
#                   also with its flash only read or in the old places, whichever slot 0x0 runs. Of a
#                   model it does not know, with a flash only read, where no table reads or where
#                   nothing reads, the web page is refused, and the menu goes on and restarts it
#   charger         whose charger JBM sets up (jbm/start/power.c), over whole starts: that of a watch
#                   just put on a model it knows, and of one taken over, for certain: also as it
#                   starts JanusOS without a word, by then; its flash only read; the table at 0x0 or
#                   both lost, with a record that says so; in the old places, whichever slot 0x0 runs.
#                   Of a model it does not know, where no table reads and nothing else says that JBM
#                   was there, or where nothing reads, not one register is written. A watch taken over
#                   has it set up before the screen, another once its model is known, which is looked
#                   for once a start, not before the screen, and never by a silent start. No wake-up
#                   from power-off, whose cause the simulator has none of
#
# Prints a line for each start, then "boot_chain: COMMAND passed", or what went wrong; exits 0 or 1.

import argparse
import contextlib
import errno
import functools
import importlib.util
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SIMNAND = os.path.join(HERE, '..', '..', 'tools', 'simnand.py')
VENDOR_WATCH = os.path.join(HERE, 'vendor_watch.py')


def module(name, path):
    """A script of the tree's: run with -I, none is on the path."""
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


simnand = module('simnand', SIMNAND)
vendor_watch = module('vendor_watch', VENDOR_WATCH)

PAGE = simnand.PAGE
BLOCK = vendor_watch.BLOCK
# The table's partition of each slot, and the slots as the boot record numbers them
# (boot/record.h, enum boot_target)
PART = {'A': vendor_watch.PART_A, 'B': vendor_watch.PART_B}
TARGET = {'A': 2, 'B': 3}
JANUS_A, JANUS_B = 0, 1
# boot/include/boot/boot.h: what a start ends QEMU with; and drivers/nand/nand_sim.c, for a cut
EXIT_TRIAL, EXIT_JBM = 77, 78
EXIT_CUT = 1
# FLASH.reg: the boot state's word (boot/include/boot/state.h), the handoff's two (boot/trial.c),
# where the program came from (jbm/guard/own.c)
REG = struct.Struct('<4I')
STATE_MAGIC, FROM0_SHIFT, FROM0_MASK = 0x4a53, 12, 0x7
TRYING_SHIFT, TARGET_NONE = 9, 7
RECOVERY_BIT = 1 << 8
HANDOFF_MAGIC = 0x4a48444f
# The boot record, two blocks of pages, one record each (boot/include/boot/record.h)
RECORD = struct.Struct('<I2HI2BHI2I2IB3x32sI')
RECORD_MAGIC, RECORD_VERSION = 0x3152424a, 1
PREPARED, IMAGE_OK, CONFIRMED, ABANDONED = 1, 2, 3, 4
RECORD_BLOCKS = 2
# How a start ended
UP, RESET, CUT, HANDOFF, JANUS = 'up', 'reset', 'power cut', 'handoff', 'JanusOS'
# CONFIG_JBM_START_LIMIT, and CONFIG_JBM_PAGE_WAIT_S in mps2_chain.conf
START_LIMIT = 3
PAGE_WAIT_S = 10
# DFU_VIEW_* (dfu/include/dfu/dfu.h)
BACKUP_ONLY, NO_BACKUP, TAKEN_OVER = 0x10, 0x20, 0x40
# The writes and erases the sweeps make at least: PREPARED, the slot's block, three pages of a
# JBM of 5000 bytes, IMAGE_OK; CONFIRMED, the backup's block, its table's six pages, its state's
LEAST_RECEIVE, LEAST_TRIAL, LEAST_BACK = 6, 9, 8
# An install of JanusOS's: PREPARED, the slot's block, three pages, /sys's block, two pages, IMAGE_OK
INSTALL_WRITES = 9
# The takeover's: the new record's block, its first page and PREPARED, the device info's block and
# page, IMAGE_OK, from slot B the copy's block and page before that; then the backup table's block,
# its six pages and its state's; then CONFIRMED
BEFORE_TABLE = {'A': 6, 'B': 8}
TABLE_WRITES = 8
# The pages of the backup table, its state's the last
TABLE_PAGES = 7
# A byte of each page of the backup table for a write to get wrong, what counts in it if anything
# does: where slot A is, and slot B; how much of A's program is copied, and of B's; which of them
# runs; the state's magic, and the slot it names
WRONG = ((0, 0x44), (0, 0x84), (1, 0), (2, 0x400), (3, 0x400), (4, 0), (5, 0x408), (6, 0), (6, 4))
# No sweep makes as many: one that does not end is a bug of its own
MOST_WRITES = 64
LOG_NAME = re.compile(r'(\d+)-[AB]\.log$')
# Of a table, the image header of partition 4, its length first
IMAGE_A = 0x1000 + (PART['A'] - 2) * 512
TAKEN = 'jbm_takeover: done, the backup table runs slot A'

MENU = os.path.join(HERE, 'menu.bridge')
TAKE = os.path.join(HERE, 'takeover.bridge')
TAKE_ON = os.path.join(HERE, 'takeover_on.bridge')
TAKE_FAILS = os.path.join(HERE, 'takeover_fails.bridge')
FULL = os.path.join(HERE, 'full.bridge')
UPDATE = os.path.join(HERE, 'self.bridge')
REFUSED = os.path.join(HERE, 'self_refused.bridge')
RESTORE = os.path.join(HERE, 'restore.bridge')
RESTORE_CLIENT = os.path.join(HERE, 'restore_client.bridge')
RESTORE_REFUSED = os.path.join(HERE, 'restore_refused.bridge')
RESTORE_FAILS = os.path.join(HERE, 'restore_fails.bridge')
ONLY_READ = os.path.join(HERE, 'only_read.bridge')
NOTHING = os.path.join(HERE, 'nothing.bridge')
LEAVE = os.path.join(HERE, 'leave.bridge')
UNSERVED = os.path.join(HERE, 'unserved.bridge')
NO_PAGE = os.path.join(HERE, 'no_page.bridge')
RAM = os.path.join(HERE, 'ram_any.bridge')
RAM_BACKUP = os.path.join(HERE, 'ram_backup.bridge')
CHARGER = os.path.join(HERE, 'charger_regs.bridge')


# JBM's slots on a watch that a JBM from before 0.0.1 took over (boot/layout.h)
OLD_SLOTS = {'A': (0xa40000, 0x200000), 'B': (0xc40000, 0x200000)}
# And JanusOS's, there and on every other watch; and /sys, where it is on both
OLD_CODE = {'A': 0x2c0000, 'B': 0x680000}
CODE = {'A': 0x6c0000, 'B': 0xa80000}
SYS = 0xe80000


class Fail(Exception):
    pass


def expect(cond, what):
    if not cond:
        raise Fail(what)


def other(slot):
    return 'B' if slot == 'A' else 'A'


def copy_sparse(src, dst):
    """A flash file's copy, its holes still holes: 136 MB, little of it used."""
    with open(src, 'rb', buffering=0) as s, open(dst, 'wb', buffering=0) as d:
        size = os.fstat(s.fileno()).st_size
        d.truncate(size)
        at = 0
        while at < size:
            try:
                at = os.lseek(s.fileno(), at, os.SEEK_DATA)
            except OSError as e:
                if e.errno == errno.ENXIO:
                    break
                raise
            end = os.lseek(s.fileno(), at, os.SEEK_HOLE)
            while at < end:
                at += os.pwrite(d.fileno(), os.pread(s.fileno(), end - at, at), at)


class Flash:
    """The flash file and its .reg, between two starts. Offsets are the flash device's, and the
    chip's but for a block swapped for a spare one, which is read there; it is never written here."""

    # JBM's slots, (offset, size) each
    jbm_slots = {'A': (0x2c0000, 0x200000), 'B': (0x4c0000, 0x200000)}

    def __init__(self, path, record):
        self.path = path
        self.reg = path + '.reg'
        self.record_off = record

    @contextlib.contextmanager
    def nand(self):
        with open(self.path, 'r+b') as f:
            yield simnand.Nand(f, self.path)

    def copy_to(self, path):
        copy_sparse(self.path, path)
        if os.path.exists(self.reg):
            copy_sparse(self.reg, path + '.reg')
        elif os.path.exists(path + '.reg'):
            os.remove(path + '.reg')

    def remove(self):
        for p in (self.path, self.reg):
            if os.path.exists(p):
                os.remove(p)

    # ---- the chip

    @staticmethod
    def pages(n, off, length):
        """The chip's pages that hold them, by sifli_bbm's table."""
        per = BLOCK // PAGE
        at = (simnand.swaps(n) or (0, {}))[1]
        return [at.get(p // per, p // per) * per + p % per
                for p in range(off // PAGE, (off + length - 1) // PAGE + 1)]

    def read(self, off, length):
        """Its bytes, whatever the ECC would say of them, as the boot loader takes them."""
        with self.nand() as n:
            data = b''.join(n.page(p) for p in self.pages(n, off, length))
        return data[off % PAGE:off % PAGE + length]

    def reads(self, off, length):
        """Whether the firmware reads them: no page of them one a cut tore."""
        with self.nand() as n:
            return all(n.reads(p) for p in self.pages(n, off, length))

    def write(self, off, data):
        with tempfile.NamedTemporaryFile(dir=os.path.dirname(self.path)) as f:
            f.write(data)
            f.flush()
            with self.nand() as n:
                simnand.write(n, off, f.name)

    def cut_at(self, count):
        """The power to go in the next start's count-th write or erase."""
        with self.nand() as n:
            simnand.cut(n, [str(count), 'stop'])

    def reset_at(self, count):
        """The next start's count-th write or erase cut short by a reset of the board."""
        with self.nand() as n:
            simnand.cut(n, [str(count)])

    def fail_at(self, count):
        """The next start's count-th write or erase to fail, its block bad from then on."""
        with self.nand() as n:
            simnand.cut(n, [str(count), 'fail'])

    def wrong_at(self, page, byte):
        """The next start's write of this page of the backup table's block to go in with this byte of
        it wrong, the chip saying nothing."""
        with self.nand() as n:
            simnand.cut(n, ['1', 'write', 'at', str(BLOCK + page * PAGE), str(PAGE), 'wrong',
                            str(byte)])

    def chip(self):
        """Every page written, and what it holds."""
        with self.nand() as n:
            return {p: n.page(p) for p in range(simnand.PAGES) if n.is_written(p)}

    def wrote(self, before):
        """The blocks that are not as they were in before, chip()'s."""
        after = self.chip()
        return {p * PAGE // BLOCK for p in before.keys() | after.keys()
                if before.get(p) != after.get(p)}

    def tear(self, off):
        """The page at off made one that does not read, its bytes as they are."""
        with self.nand() as n:
            simnand.tear(n, off)

    def swaps(self):
        """sifli_bbm's table, its version and the blocks swapped; None for none."""
        with self.nand() as n:
            return simnand.swaps(n)

    def first(self):
        """Block 0, the table at 0x0's, as the chip has it: each page, and whether it reads."""
        with self.nand() as n:
            return [(n.page(p), n.is_written(p), n.reads(p)) for p in range(BLOCK // PAGE)]

    def left(self, table):
        """The backup table's block left with table's bytes, no page of it reading by the ECC."""
        self.write(BLOCK, table)
        for off in range(0, BLOCK, PAGE):
            if table[off:off + PAGE] != b'\xff' * PAGE:
                self.tear(BLOCK + off)

    def play(self, kind):
        """The chip the fake NAND plays from the next start on (tools/simnand.py)."""
        with self.nand() as n:
            simnand.chip(n, kind)

    # ---- the tables

    def main(self):
        return self.read(0, BLOCK)

    def backup(self):
        return self.read(BLOCK, BLOCK)

    def starts(self):
        """Whether the boot ROM finds the boot loader: by the table at 0x0 alone (boot/ftab.h)."""
        magic, = struct.unpack_from('<I', self.main())
        return magic == vendor_watch.FTAB_MAGIC and self.reads(0, vendor_watch.FTAB_SIZE)

    def loader(self):
        """The slot the boot loader starts, A or B, and by which table: 'backup' or '0x0'."""
        table, which = vendor_watch.effective(self.main(), self.backup())
        part = vendor_watch.running(table)
        slot = next((s for s, p in PART.items() if p == part), None)
        expect(slot is not None, f'the {which} table runs no code slot: the watch is dead')
        return slot, which

    def slot(self, slot, table=None):
        """Where slot is, by the table the boot loader goes by, or another: (offset, size)."""
        table = table or vendor_watch.effective(self.main(), self.backup())[0]
        base, size = struct.unpack_from('<II', table, 4 + 16 * PART[slot])
        return base - vendor_watch.NAND_BASE, size

    def taken(self):
        """Whether the backup table is JBM's: it reads, by the ECC, and runs a slot of JBM's."""
        slot, which = self.loader()
        return which == 'backup' and self.reads(BLOCK, BLOCK) and \
            self.slot(slot) == self.jbm_slots[slot]

    # ---- the boot record

    def records(self):
        """Its pages that check: (offset, fields)."""
        recs = []
        for b in range(RECORD_BLOCKS):
            for i in range(BLOCK // PAGE):
                off = self.record_off + b * BLOCK + i * PAGE
                if not self.reads(off, PAGE):
                    continue
                p = self.read(off, RECORD.size)
                if p == b'\xff' * len(p):
                    break
                f = RECORD.unpack(p)
                if f[0] == RECORD_MAGIC and f[-1] == zlib.crc32(p[:-4]):
                    recs.append((off, f))
        return recs

    def record(self, targets=TARGET):
        """What it says of JBM's slots, or of others' targets, as boot/rec.c's scan() has it:
        {slot: dict}, None for a slot nothing was prepared in."""
        recs = [{'type': f[2], 'seq': f[3], 'target': f[4], 'image': f[7], 'len': f[8],
                 'crc': f[9], 'sys': f[10:12]} for _, f in self.records()]
        slots = dict.fromkeys(targets)
        for r in sorted(recs, key=lambda r: r['seq']):
            slot = next((s for s, t in targets.items() if t == r['target']), None)
            if slot is None:
                continue
            now = slots[slot]
            if r['type'] == PREPARED:
                if now is None or r['seq'] > now['image']:
                    slots[slot] = {'image': r['seq'], 'ok': False, 'confirmed': False,
                                   'abandoned': False, 'len': 0, 'crc': 0, 'sys': (0, 0)}
            elif now is None or r['image'] != now['image']:
                continue
            elif r['type'] == IMAGE_OK:
                now.update(ok=True, len=r['len'], crc=r['crc'], sys=r['sys'])
            elif r['type'] == CONFIRMED:
                now['confirmed'] = True
            elif r['type'] == ABANDONED:
                now['abandoned'] = True
        return slots

    def begin(self, target):
        """An install into target begun, as a new boot record has it."""
        page = RECORD.pack(RECORD_MAGIC, RECORD_VERSION, PREPARED, 1, target, 0, 0, 1, 0, 0, 0, 0,
                           0, b'', 0)
        self.write(self.record_off, page[:-4] + struct.pack('<I', zlib.crc32(page[:-4])))
        expect(self.record({'it': target})['it'] is not None, 'no such record')

    def came_up(self, target):
        """JanusOS's word in the record, in the page after the last, that it came up from target."""
        recs = self.records()
        at, last = max(recs, key=lambda r: r[1][3])
        image = max(f[3] for _, f in recs if (f[2], f[4]) == (PREPARED, target))
        page = RECORD.pack(RECORD_MAGIC, RECORD_VERSION, CONFIRMED, last[3] + 1, target, 0, 0, image,
                           0, 0, 0, 0, 0xff, b'', 0)
        block = at // BLOCK * BLOCK
        self.write(block, self.read(block, at + PAGE - block) + page[:-4] +
                   struct.pack('<I', zlib.crc32(page[:-4])))

    def whole(self, slot):
        """Whether slot holds the JBM the record has in it, all of it, and not given up."""
        r = self.record()[slot]
        off, size = self.jbm_slots[slot]
        return r is not None and r['ok'] and not r['abandoned'] and 0 < r['len'] <= size and \
            self.reads(off, r['len']) and zlib.crc32(self.read(off, r['len'])) == r['crc']

    # ---- FLASH.reg

    def retained(self):
        try:
            with open(self.reg, 'rb') as f:
                return REG.unpack(f.read(REG.size).ljust(REG.size, b'\0'))
        except FileNotFoundError:
            return 0, 0, 0, 0

    def retain(self, *words):
        with open(self.reg, 'wb') as f:
            f.write(REG.pack(*words))

    def set_recovery(self):
        """JBM's menu asked for, as JanusOS does it."""
        self.retain(STATE_MAGIC << 16 | TARGET_NONE << TRYING_SHIFT | RECOVERY_BIT,
                    *self.retained()[1:])

    def set_count(self, count):
        self.retain(STATE_MAGIC << 16 | TARGET_NONE << TRYING_SHIFT | count << FROM0_SHIFT,
                    *self.retained()[1:])

    def count(self):
        """JBM's starts in a row that did not come up, as the boot state has them."""
        w = self.retained()[0]
        return w >> FROM0_SHIFT & FROM0_MASK if w >> 16 == STATE_MAGIC else 0

    def handoff(self):
        """The slot of a handoff no program has read yet, or None."""
        _, magic, target, _ = self.retained()
        if magic != HANDOFF_MAGIC:
            return None
        return next((s for s, t in TARGET.items() if t == target), '?')

    def hand_to(self, slot):
        """The handoff as the trampoline leaves it for slot's program."""
        state, _, _, off = self.retained()
        self.retain(state, HANDOFF_MAGIC, TARGET[slot], off)

    def started_from(self, off):
        """Where the program started next is in the flash, 0 for not in it."""
        self.retain(*self.retained()[:3], off)


class Start:
    """One start: whose program ran, by what, what it printed and how it ended."""

    def __init__(self, slot, by, log):
        self.slot, self.by, self.log = slot, by, log
        self.text, self.end, self.to = '', None, None

    def has(self, text):
        return text in self.text

    def up(self):
        """Up in its menu, no error screen on the way."""
        return self.end == UP and self.has('screen: menu') and not self.has('jbm: stopped, ')

    def expect(self, cond, what):
        expect(cond, f'{what} ({self.log})')


class Watch:
    def __init__(self, a):
        self.a = a
        self.programs = dict(a.programs)
        self.flash = Flash(a.flash, a.record)
        # The slot JBM exited for, started next
        self.handed = None
        # The slot of JBM's that runs on the watch as fresh() has it, and the other, for an update
        self.at, self.to = 'A', 'B'
        # What a test's starts are not to change: the slot that runs; and no start ever, block 0
        self.fixed = None
        self.first = None
        # Where the programs are told they come from, if not from their slot: 0 for not told, as
        # one byte for byte another slot's too, which does not know which it is
        self.came_from = None
        # The board's RAM, in a file, while a test has it kept over a reset
        self.ram = None
        self.n = max((int(m[1]) for m in map(LOG_NAME.match, os.listdir(a.out)) if m), default=0)

    def fresh(self, path=None):
        """The flash file as path has it, --from's by default: a watch taken over, off."""
        Flash(path or self.a.start_from, self.a.record).copy_to(self.flash.path)
        self.handed = None
        slot, _ = self.flash.loader()
        if path is None:
            self.at, self.to = slot, other(slot)
        expect(self.flash.taken() and self.flash.whole(slot), 'not a watch taken over')
        if self.a.tables:
            name = 'old_a' if self.flash.jbm_slots == OLD_SLOTS else 'promax'
            with open(os.path.join(self.a.tables, f'ftab_vendor_{name}.bin'), 'rb') as f:
                table = f.read()
            expect(self.flash.main() == table.ljust(BLOCK, b'\xff'),
                   'the table at 0x0 is not that of such a watch')
        self.first = self.flash.first()
        self.fix()

    def expect_first(self, what):
        """Block 0, without whose table the boot loader starts nothing, is what it was."""
        expect(self.flash.first() == self.first, f'{what}: block 0 was written')

    def fix(self, slot=None):
        """What is in slot now, by default the one fresh() had running, is what is to stay."""
        slot = slot or self.at
        off, size = self.flash.jbm_slots[slot]
        self.fixed = (slot, self.flash.read(off, size))

    def expect_fixed(self, what):
        slot, was = self.fixed
        off, _ = self.flash.jbm_slots[slot]
        self.expect_first(what)
        expect(self.flash.read(off, len(was)) == was and self.flash.reads(off, len(was)),
               f'{what}: slot {slot} was written')

    def power_off(self):
        """The power gone, and back: nothing kept but the flash."""
        self.handed = None
        self.flash.retain(0, 0, 0, 0)

    def next(self):
        """The slot to start now, and by what: the handoff written."""
        if self.handed is not None:
            slot, self.handed = self.handed, None
            self.flash.hand_to(slot)
            return slot, 'handoff'
        return self.flash.loader()

    def start(self, script=MENU):
        """One start of the watch, with the bridge's script."""
        slot, by = self.next()
        if self.first is None:
            self.first = self.flash.first()
        self.flash.started_from(self.flash.slot(slot)[0] if self.came_from is None
                                else self.came_from)
        self.n += 1
        s = Start(slot, by, os.path.join(self.a.out, f'{self.n:02}-{slot}.log'))
        with open(s.log, 'w') as f:
            print(f'boot_chain: slot {slot}, by {by}: {self.programs[slot]}', file=f, flush=True)
            rc = subprocess.run([self.a.bridge, '--no-sys', '--no-reboot', '--script', script,
                                 *(('--ram', self.ram) if self.ram else ()),
                                 '--flash', self.flash.path, self.programs[slot]],
                                stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT,
                                timeout=120).returncode
        with open(s.log, errors='replace') as f:
            s.text = f.read()
        self.ended(s, rc)
        self.expect_first(f'start {self.n}')
        print(f'start {self.n}: slot {slot}, by {by}: {s.end}{" to " + s.to if s.to else ""}, '
              f'{s.log}', flush=True)
        return s

    def ended(self, s, rc):
        """How s ended, and what of the watch that leaves."""
        s.expect(not s.has('ZEPHYR FATAL ERROR'), 'JBM crashed')
        m = re.search(r'^bridge: QEMU exited, status (-?\d+)$', s.text, re.M)
        if m is None:
            s.expect(rc == 0, 'the script did not come to its end')
            s.end = UP
            return
        status = int(m[1])
        if status == EXIT_CUT:
            s.end = CUT
            self.power_off()
        elif status == EXIT_JBM:
            named = re.findall(r'boot: trial jbm ([AB])$', s.text, re.M)
            s.expect(named, 'JBM started another out of its RAM, no slot\'s')
            s.end, s.to = HANDOFF, named[-1]
            self.handed = s.to
        else:
            s.expect(status in (0, EXIT_TRIAL), f'QEMU ended with status {status}')
            s.end = RESET if status == 0 else JANUS

    def settle(self):
        """Starts by the boot loader until one stays in its menu, none before it but one that
        restarts the watch itself, into the other slot; the last one."""
        for _ in range(3):
            s = self.start()
            s.expect(not s.has('jbm: stopped, '), 'an error screen')
            if s.end == UP:
                break
            s.expect(s.end == RESET and s.has('jbm_takeover: restarting into slot'),
                     f'not up: {s.end}')
        s.expect(s.up(), 'not in its menu')
        return s


# ---- an update, and what is to be true after it

def expect_backup(w, slot):
    """The backup table reads, by the ECC too, and runs slot, which holds a whole JBM."""
    state = w.flash.backup()[vendor_watch.INFO_OFFSET + 4]
    expect(w.flash.loader() == (slot, 'backup') and w.flash.reads(BLOCK, BLOCK) and
           state == {'A': 1, 'B': 2}[slot], f'the backup table does not run slot {slot}')
    expect(w.flash.whole(slot), f'slot {slot} is not the JBM the record has')


def receive(w, slot):
    """An update of JBM into slot, which its sender then starts on trial."""
    s = w.start(UPDATE)
    s.expect(s.end == HANDOFF and s.to == slot, f'the update did not go into slot {slot}')
    s.expect(w.flash.whole(slot) and not w.flash.record()[slot]['confirmed'],
             f'slot {slot} is not a JBM received and not yet confirmed')
    return s


def trial(w, slot):
    """The start receive() asked for: up, confirmed, and the backup table's."""
    s = w.start()
    s.expect(s.slot == slot and s.by == 'handoff' and
             s.has(f'jbm_self: started as JBM {slot}, on trial'), f'JBM {slot} not on trial')
    s.expect(s.up() and re.search(r'jbm: model HK10 (?:Pro Max\+?|ULTRA3):', s.text),
             f'JBM {slot} not up on its watch')
    s.expect(s.has(f'jbm_self: JBM {slot} confirmed, the backup table runs it') and
             w.flash.record()[slot]['confirmed'], f'JBM {slot} not confirmed')
    expect_backup(w, slot)
    return s


def update(w, slot):
    receive(w, slot)
    return trial(w, slot)


def nothing_more(w, slot):
    """A start of slot's, by the backup table, that has nothing to do and writes nothing."""
    before = w.flash.chip()
    s = w.start()
    s.expect(s.slot == slot and s.by == 'backup' and s.up(), f'JBM {slot} not up by the backup')
    s.expect(not s.has('jbm_self:') and not s.has('jbm_takeover:') and
             w.flash.chip() == before, 'a start with nothing to do wrote')


# ---- the commands

def just_put(w, jbm='A', tables='promax', model='promax', more=(), chip='known', bbm=True):
    """FLASH made a watch whose own firmware has just put JBM on it, into slot jbm: of tables,
    the build's, its own firmware in the other slot saying that it is a model, or as
    vendor_watch.py's more has it; what that firmware kept where the record and the device info
    will be; with a flash chip of this kind, and bbm, sifli_bbm's table on it."""
    expect(w.a.tables, f'{w.a.command} needs --tables')
    simnand.new(w.flash.path)
    if bbm:
        with w.flash.nand() as n:
            simnand.table(n)
    w.power_off()
    tables = [os.path.join(w.a.tables, f'ftab_vendor_{tables}{x}.bin') for x in ('', '_backup')]
    r = subprocess.run([sys.executable, '-I', VENDOR_WATCH, 'put', SIMNAND, w.flash.path, *tables,
                        '--jbm', jbm, '--model', model, *more], capture_output=True, text=True)
    expect(r.returncode == 0, f'vendor_watch: {r.stdout}{r.stderr}')
    for n, off in enumerate((w.a.record, w.a.record + BLOCK, DEVINFO)):
        w.flash.write(off, vendor_watch.old_data(n))
    w.first = w.flash.first()
    w.flash.play(chip)


def cmd_take(w):
    just_put(w)
    jbm = w.flash.read(w.flash.slot('A')[0], PAGE)
    # Its first start on the watch writes nothing: the install is what takes it over
    before = w.flash.chip()
    s = w.start()
    s.expect(s.up() and s.slot == 'A' and w.flash.chip() == before, 'the first start wrote')
    s = w.start(TAKE)
    s.expect(s.end == UP and s.has(TAKEN), 'not taken over')
    off, size = w.flash.slot('A')
    length, = struct.unpack_from('<I', w.flash.backup(), IMAGE_A)
    s.expect(w.flash.taken() and length == size, 'the backup table does not boot all of slot A')
    record = w.flash.record()
    s.expect(w.flash.read(off, PAGE) == jbm and record['A']['confirmed'] and record['B'] is None,
             'slot A is not JBM, confirmed, or B has one')
    expect_backup(w, 'A')
    nothing_more(w, 'A')


def cmd_run(w):
    script = w.a.words[0] if w.a.words else MENU
    starts = int(w.a.words[1]) if len(w.a.words) > 1 else 10
    s = w.start(script)
    for _ in range(starts - 1):
        if s.end in (UP, JANUS):
            break
        s = w.start()
    cmd_state(w)
    expect(s.end in (UP, JANUS), f'nothing stays up in {starts} starts')


def cmd_state(w):
    f = w.flash
    for name, off in (('0x0', 0), ('backup', BLOCK)):
        t = f.read(off, BLOCK)
        slot = next((s for s, p in PART.items() if p == vendor_watch.running(t)), 'none')
        there = struct.unpack_from('<I', t)[0] == vendor_watch.FTAB_MAGIC
        print(f'table {name}: {"runs slot " + slot if there else "none"}'
              f'{"" if f.reads(off, BLOCK) else ", torn"}')
    print('the boot loader starts slot %s, by the %s table' % f.loader())
    for slot, r in f.record().items():
        says = 'empty' if r is None else 'prepared' if not r['ok'] else f'{r["len"]} bytes'
        if r is not None:
            says += (', confirmed' if r['confirmed'] else '') + \
                (', given up' if r['abandoned'] else '')
        print(f'JBM {slot}: {says}; {"whole" if f.whole(slot) else "nothing to start"}')
    print(f'starts not up: {f.count()}, a handoff not read: {f.handoff()}')


# ---- the tests

def case_self(w):
    update(w, w.to)
    w.expect_fixed('the update')
    expect(vendor_watch.running(w.flash.main()) == PART['A'], '0x0 does not run slot A')
    nothing_more(w, w.to)
    w.expect_fixed('the start after')


def case_self_back(w):
    update(w, w.to)
    update(w, w.at)
    nothing_more(w, w.at)


def way_back(w, what):
    """The JBM the boot loader starts has hung as often as JBM lets it: back to the other slot's."""
    slot, _ = w.flash.loader()
    to = other(slot)
    if b'Janus Boot Manager ' not in w.flash.read(w.flash.jbm_slots[to][0], PAGE):
        # What the updates bring has no version, and a JBM of none is not gone back to
        give_version(w, to, '0.0.0-0123456')
        w.fix()
    w.flash.set_count(START_LIMIT)
    s = w.start()
    s.expect(s.slot == slot and s.end == RESET, f'{what}: no way back from a JBM {slot} that hangs')
    expect_backup(w, other(slot))
    w.expect_fixed(f'the way back after {what}')


def after_cut(w, what):
    """The power gone in a write, and back: the watch starts, comes up, and takes an update; and
    from the new JBM, that one or the one it was cut in, it goes back if it hangs."""
    slot, which = w.flash.loader()
    expect(w.flash.whole(slot),
           f'{what}: the boot loader starts slot {slot}, by the {which} table, no whole JBM')
    w.expect_fixed(what)
    if slot == w.to:
        cut = Flash(w.flash.path + '.cut', w.a.record)
        w.flash.copy_to(cut.path)
        way_back(w, what)
        cut.copy_to(w.flash.path)
        cut.remove()
        w.power_off()
    s = w.settle()
    w.expect_fixed(f'the starts after {what}')
    expect_backup(w, s.slot)
    # A trial the power ended is over: no other start is to take that JBM for one on trial
    r = w.flash.record()[other(s.slot)]
    s.expect(r is None or not r['ok'] or r['confirmed'] or r['abandoned'],
             f'JBM {other(s.slot)}, not confirmed, not given up')
    update(w, other(s.slot))
    w.fix()
    way_back(w, what)


def sweep(w, base, script, handed, least):
    """A start from the flash file base, of handed's on trial or by the boot loader, the power
    going in its first write or erase, then in its second, and so on, until it makes no more: that
    start, which came to its end."""
    for n in range(1, MOST_WRITES):
        w.fresh(base)
        w.handed = handed
        w.flash.cut_at(n)
        s = w.start(script)
        if s.end != CUT:
            print(f'boot_chain: {n - 1} writes and erases')
            s.expect(n - 1 >= least, f'cut at {n - 1} writes and erases, of at least {least}')
            return s
        what = re.search(r'nand: (power cut .*)$', s.text, re.M)
        # None in one so early that the log is not up
        what = what[1] if what else 'power cut before the log'
        print(f'cut {n}: {what}')
        after_cut(w, f'cut {n}, {what}')
    raise Fail(f'{MOST_WRITES} writes, and no end')


def given_up(w, s):
    """The start s, of the JBM that ran before, gave the new one up. Slot B's puts itself into slot A
    then, which 0x0 runs."""
    s.expect(s.slot == w.at and s.up() and
             s.has(f'jbm_self: the new JBM {w.to} did not come up, given up'),
             f'JBM {w.to} not given up')
    if w.to == 'A':
        same_as_b(w)
    else:
        s.expect(w.flash.record()['B']['abandoned'], 'JBM B not given up in the record')


def case_self_twin(w):
    receive(w, w.to)
    w.power_off()
    w.came_from = 0
    given_up(w, w.start())
    w.came_from = None
    expect_backup(w, w.at)
    update(w, w.to)


def case_self_cut_receive(w):
    s = sweep(w, w.a.start_from, UPDATE, None, LEAST_RECEIVE)
    s.expect(s.end == HANDOFF and s.to == w.to, f'the update did not go into slot {w.to}')
    w.power_off()
    after_cut(w, 'the power gone before the trial')


def case_self_cut_trial(w):
    base = Flash(w.flash.path + '.base', w.a.record)
    receive(w, w.to)
    w.flash.copy_to(base.path)
    s = sweep(w, base.path, MENU, w.to, LEAST_TRIAL)
    s.expect(s.up() and s.has(f'jbm_self: JBM {w.to} confirmed, the backup table runs it'),
             f'JBM {w.to} not confirmed')
    expect_backup(w, w.to)
    base.remove()


def hang(w, slot, count):
    """A start of slot's that hangs before it is up, the count-th in a row, until the watchdog."""
    s = w.start()
    s.expect(s.slot == slot and s.end == RESET and s.has('jbm: stalling before it is up') and
             s.has('watchdog: jbm has not checked in'), f'JBM {slot} did not hang')
    s.expect(w.flash.count() == count and s.has(f'jbm: start {count} of JBM not yet up'),
             f'{w.flash.count()} starts counted, not {count}')
    return s


def case_trial_hangs(w):
    good, w.programs[w.to] = w.programs[w.to], w.a.stalled
    receive(w, w.to)
    backup = w.flash.backup()
    hang(w, w.to, 1)
    expect(not w.flash.record()[w.to]['confirmed'], f'JBM {w.to} hung, and is confirmed')
    s = w.start()
    given_up(w, s)
    s.expect(s.by == 'backup' and w.flash.backup() == backup, 'the backup table was written')
    s.expect(w.flash.count() == 0, 'the count of starts not cleared')
    w.expect_fixed('the trial')
    nothing_more(w, w.at)
    w.programs[w.to] = good
    update(w, w.to)


def case_trial_unserving(w):
    good, w.programs[w.to] = w.programs[w.to], w.a.unserving
    receive(w, w.to)
    backup = w.flash.backup()
    s = w.start()
    s.expect(s.slot == w.to and s.by == 'handoff' and s.end == RESET and
             s.has('jbm: a JBM for another watch: this start counts as one that failed'),
             f'JBM {w.to}, for another watch, went on')
    s.expect(not w.flash.record()[w.to]['confirmed'] and w.flash.backup() == backup,
             f'JBM {w.to}, for another watch, is confirmed')
    s = w.start()
    given_up(w, s)
    s.expect(s.by == 'backup', 'not by the backup table')
    w.expect_fixed('the trial')
    w.programs[w.to] = good
    update(w, w.to)


def case_hangs_later(w):
    good = w.programs[w.to]
    update(w, w.to)
    w.programs[w.to] = w.a.stalled
    before = w.flash.chip()
    for k in range(START_LIMIT):
        hang(w, w.to, k + 1)
    expect(w.flash.chip() == before, 'a start that hung wrote')
    s = w.start()
    s.expect(s.slot == w.to and s.end == RESET, 'the start past the limit did not restart the watch')
    # Nothing of the board's in its log: before the logger, and every driver that starts after it
    s.expect(not re.search(r'^\[ *\d+\.\d+\]|^\*\*\*', s.text, re.M),
             'the start past the limit brought something up')
    wrote = w.flash.wrote(before)
    s.expect(wrote == {1}, f'blocks {sorted(wrote)} written, not the backup table\'s alone')
    s.expect(w.flash.count() == 0, 'the count of starts not cleared')
    w.expect_fixed('the way back')
    expect_backup(w, w.at)
    nothing_more(w, w.at)
    nothing_more(w, w.at)
    w.programs[w.to] = good
    update(w, w.to)


def crc_force(data, at, want):
    """data with its 4 bytes at at chosen for its CRC-32 to be want: the CRC is affine in the
    data's bits, so the bits of those 4 that change it are found over GF(2) and combined."""
    def crc(word):
        return zlib.crc32(data[:at] + word.to_bytes(4, 'little') + data[at + 4:])
    base, basis = crc(0), {}
    # The change of the CRC that each bit makes, reduced: by its highest bit, (change, bits)
    for bit in range(32):
        v, c = crc(1 << bit) ^ base, 1 << bit
        for p in sorted(basis, reverse=True):
            if v >> p & 1:
                v, c = v ^ basis[p][0], c ^ basis[p][1]
        if v:
            basis[v.bit_length() - 1] = (v, c)
    need, word = want ^ base, 0
    for p in sorted(basis, reverse=True):
        if need >> p & 1:
            need, word = need ^ basis[p][0], word ^ basis[p][1]
    expect(need == 0, 'no 4 bytes give that CRC')
    return data[:at] + word.to_bytes(4, 'little') + data[at + 4:]


def another_program(w, version):
    """The slot that ran before no longer what the record has: one bit of it turned over."""
    off, _ = w.flash.jbm_slots[w.at]
    data = bytearray(w.flash.read(off, PAGE))
    data[PAGE // 2] ^= 1
    w.flash.write(off, bytes(data))
    expect(not w.flash.whole(w.at), f'slot {w.at} is still what the record has')


def give_version(w, slot, version):
    """The made up JBM in slot of version, its length and CRC still the record's."""
    off, _ = w.flash.jbm_slots[slot]
    was = w.flash.read(off, w.flash.record()[slot]['len'])
    # In the place of the version it has; an update's has none
    at = max(was.find(b'Janus Boot Manager '), 8)
    new = f'Janus Boot Manager {version}'.encode() + b'\0'
    data = was[:at] + new + was[at + len(new):]
    w.flash.write(off, crc_force(data, len(data) - 4, zlib.crc32(was)))
    expect(w.flash.whole(slot), f'slot {slot} is not what the record has')


def same_version(w, version):
    """The slot that ran before of version too."""
    give_version(w, w.at, version)


def case_hangs_alone(w):
    base = Flash(w.flash.path + '.base', w.a.record)
    update(w, w.to)
    w.flash.copy_to(base.path)
    w.programs[w.to] = w.a.stalled
    for change, why in ((another_program, 'the other JBM slot is not what the record has'),
                        (same_version, 'the other JBM slot is this JBM\'s version, or none')):
        w.fresh(base.path)
        s = hang(w, w.to, 1)
        version = re.search(r'jbm: Janus Boot Manager (\d\S*)$', s.text, re.M)
        s.expect(version, 'JBM did not say its version')
        change(w, version[1])
        before = w.flash.chip()
        for k in range(1, START_LIMIT):
            hang(w, w.to, k + 1)
        # Past the limit too it goes on as ever, to hang again, every time
        for k in range(START_LIMIT, START_LIMIT + 2):
            s = hang(w, w.to, k + 1)
            s.expect(s.has(f'jbm: JBM did not come up {START_LIMIT} times in a row, nothing '
                           f'written: {why} ('), 'why nothing was written not said')
        expect(w.flash.chip() == before, f'{why}, and written')
        expect_backup(w, w.to)
    base.remove()


def torn(w, nth, by):
    """An update into the other slot, the power gone in write nth of its trial: confirmed, the backup
    table torn, and the boot loader's next start by the table by."""
    receive(w, w.to)
    w.flash.cut_at(nth)
    s = w.start()
    s.expect(s.end == CUT and w.flash.record()[w.to]['confirmed'] and
             not w.flash.reads(BLOCK, BLOCK), f'the backup table not torn, JBM {w.to} confirmed')
    s.expect(w.flash.loader()[1] == by, f'the boot loader does not go by the {by} table')


def case_torn_update(w):
    torn(w, LEAST_TRIAL, 'backup')
    # Nothing to go back to, nor the backup set right: as many starts as leave it (takeover.h)
    another_program(w, None)
    w.flash.set_count(START_LIMIT)
    before = w.flash.chip()
    s = w.start(REFUSED)
    s.expect(s.slot == w.to and s.up() and s.has('the backup left as it is'),
             'the backup not left as it is')
    s.expect(s.has('no update of JBM while the backup table does not read'),
             'an update taken, the backup not reading')
    s.expect(w.flash.chip() == before, 'an update refused, and written')
    s = w.start()
    s.expect(s.slot == w.to and s.up(), f'JBM {w.to} not up')
    expect_backup(w, w.to)
    if w.to == 'B':
        same_as_b(w)
    nothing_more(w, w.to)
    update(w, w.at)


def case_back_cut(w):
    base = Flash(w.flash.path + '.base', w.a.record)
    update(w, w.to)
    w.flash.set_count(START_LIMIT)
    w.flash.copy_to(base.path)
    s = sweep(w, base.path, MENU, None, LEAST_BACK)
    s.expect(s.slot == w.to and s.end == RESET, 'the start past the limit did not go back')
    expect_backup(w, w.at)
    base.remove()


def case_torn_back(w):
    base = Flash(w.flash.path + '.base', w.a.record)
    w.flash.copy_to(base.path)
    for nth, by, slot in ((LEAST_TRIAL, 'backup', w.to), (LEAST_TRIAL - 1, '0x0', 'A')):
        w.fresh(base.path)
        torn(w, nth, by)
        give_version(w, w.to, '0.0.0-0123456')
        w.flash.set_count(START_LIMIT)
        s = w.start()
        s.expect(s.slot == slot and s.end == RESET, 'the start past the limit did not go back')
        expect_backup(w, other(slot))
        w.expect_fixed('the way back')
        nothing_more(w, other(slot))
        update(w, slot)
    base.remove()


# ---- a watch JBM was just put on, and its own firmware back

# The watches: the tables, and the model the watch's own firmware says, if any
WATCHES = (('promax', 'promax'), ('unknown', 'none'), ('ultra3', 'ultra3'))


def expect_vendor(w, jbm, what):
    """The boot loader starts the watch's own firmware, in the slot JBM is not in, by a backup
    table that reads and names it for the next update of the watch's own firmware too."""
    slot, which = w.flash.loader()
    state = w.flash.backup()[vendor_watch.INFO_OFFSET + 4]
    expect(slot == other(jbm) and which == 'backup' and w.flash.reads(BLOCK, BLOCK) and
           state == {'A': 1, 'B': 2}[slot], f'{what}: slot {slot} starts, by the {which} table')
    start = w.flash.read(w.flash.slot(slot)[0], 64)
    expect(start.startswith(vendor_watch.VENDOR), f'{what}: slot {slot} is not the watch\'s own')


def goes_back(w, jbm, what):
    """The start past the limit: before it brings anything up, the backup table's block and no
    other is written, and the watch's own firmware is what starts next."""
    before = w.flash.chip()
    s = w.start()
    s.expect(s.slot == jbm and s.end == RESET, f'{what}: the watch does not go back')
    s.expect(not re.search(r'^\[ *\d+\.\d+\]|^\*\*\*', s.text, re.M),
             f'{what}: the start that goes back brought something up')
    wrote = w.flash.wrote(before)
    s.expect(wrote == {1}, f'{what}: blocks {sorted(wrote)} written, not the backup table\'s')
    s.expect(w.flash.count() == 0, f'{what}: the count of starts not cleared')
    expect_vendor(w, jbm, what)


def ask_back(w, what, script=None):
    """The restore, confirmed in the menu, where only the way back will do: nothing written, a
    restart."""
    before = w.flash.chip()
    s = w.start(script or RESTORE)
    s.expect(s.end == RESET and s.has('jbm: restarting for the way back'),
             f'{what}: the way back not asked for')
    s.expect(w.flash.chip() == before, f'{what}: written before the way back')
    s.expect(w.flash.count() == START_LIMIT, f'{what}: {w.flash.count()} starts counted')
    return s


def case_given_back(w):
    for tables, model in WATCHES:
        for jbm in PART:
            what = f'{tables}, JBM in {jbm}'
            just_put(w, jbm, tables, model, chip='unlisted')
            ask_back(w, what)
            goes_back(w, jbm, what)


def back_cuts(w, jbm, what, more=1):
    """The start past the limit, of the watch as it is, the power going in its first write or
    erase, then in its second, and so on, until it makes no more and the watch has gone back. After
    each the boot loader starts the watch's own firmware, or JBM: then the same again, the cuts of
    this other try too, more times, and once with none. The number of each cut, when all that is
    done, with the watch off after it."""
    base = Flash(f'{w.flash.path}.base{more}', w.a.record)
    w.flash.copy_to(base.path)
    before = w.flash.chip()
    for n in range(1, MOST_WRITES):
        base.copy_to(w.flash.path)
        w.flash.set_count(START_LIMIT)
        w.flash.cut_at(n)
        s = w.start()
        if s.end != CUT:
            s.expect(s.end == RESET and n - 1 == LEAST_BACK,
                     f'{what}: {n - 1} writes and erases, of {LEAST_BACK}')
            expect_vendor(w, jbm, what)
            break
        at = f'{what}, cut {n}'
        wrote = w.flash.wrote(before)
        s.expect(wrote <= {1}, f'{at}: blocks {sorted(wrote)} written')
        s.expect(w.flash.starts(), f'{at}: the table at 0x0 does not read')
        slot, which = w.flash.loader()
        # By the table at 0x0 the slot it has always had, A
        s.expect(slot == 'A' if which == '0x0' else slot == other(jbm),
                 f'{at}: slot {slot} starts, by the {which} table')
        if slot == jbm:
            cut = Flash(f'{w.flash.path}.cut{more}', w.a.record)
            w.flash.copy_to(cut.path)
            if more > 0:
                for _ in back_cuts(w, jbm, at, more - 1):
                    pass
            else:
                w.flash.set_count(START_LIMIT)
                goes_back(w, jbm, at)
            cut.copy_to(w.flash.path)
            cut.remove()
            w.power_off()
        yield n
    base.remove()


def case_given_back_cut(w):
    for tables, chip in (('promax', 'unlisted'), ('promax', 'known'), ('ultra3', 'known')):
        for jbm in PART:
            what = f'{tables}, a chip {chip}, JBM in {jbm}'
            just_put(w, jbm, tables, tables, chip=chip)
            for n in back_cuts(w, jbm, what):
                if w.flash.loader()[0] == jbm and n in (1, LEAST_BACK - 1):
                    menu_back(w, jbm, chip, f'{what}, cut {n}')


def gone_wrong(w, s, page, byte, what):
    """In start s a page of the backup table went in wrong, and the chip said nothing of it. The
    state, which has the boot loader take the table, is not in unless the table is whole; and that
    write seen to be wrong, nothing is left of the two."""
    state, = struct.unpack_from('<I', w.flash.backup(), vendor_watch.INFO_OFFSET)
    s.expect(page * PAGE == vendor_watch.INFO_OFFSET or state != vendor_watch.FTAB_MAGIC,
             f'{what}: the boot loader takes a table that did not go in as it was to')
    with w.flash.nand() as n:
        left = [p for p in range(BLOCK // PAGE) if n.is_written(BLOCK // PAGE + p)]
    s.expect(not left and w.flash.loader() == ('A', '0x0'),
             f'{what}: pages {left} of the backup table are left')
    s.expect(s.end == UP, f'{what}: not up')


def back_wrong(w, jbm, chip, early):
    """Each page wrong in turn, as the way back writes the table, early, or the menu's restore."""
    for page, byte in WRONG:
        what = f'{"the way back" if early else "the restore"}, JBM in {jbm}, page {page} ' \
               f'byte {byte:#x} wrong'
        just_put(w, jbm, chip=chip)
        before = w.flash.chip()
        w.flash.wrong_at(page, byte)
        if early:
            w.flash.set_count(START_LIMIT)
        s = w.start(MENU if early else RESTORE_FAILS)
        s.expect(s.has('the backup table did not write (' if early else
                       'jbm_restore: writing the backup table failed (-5)'), f'{what}: not seen')
        gone_wrong(w, s, page, byte, what)
        s.expect(w.flash.wrote(before) == {1}, f'{what}: another block written')
        # By the table at 0x0 it is slot A's program: JBM, which goes back at the next try, or the
        # watch's own firmware, where it was to go
        if jbm == 'A':
            w.power_off()
            w.flash.set_count(START_LIMIT)
            goes_back(w, jbm, what)
        else:
            start = w.flash.read(w.flash.slot('A')[0], 64)
            expect(start.startswith(vendor_watch.VENDOR), f"{what}: slot A is not the watch's own")


def case_given_back_wrong(w):
    for chip in ('unlisted', 'known'):
        for jbm in PART:
            back_wrong(w, jbm, chip, True)
            # The block bad from a page on: what is in it stays, but the state does not go in
            what = f'a chip {chip}, JBM in {jbm}, the fourth write failed'
            just_put(w, jbm, chip=chip)
            w.flash.set_count(START_LIMIT)
            w.flash.fail_at(5)
            s = w.start()
            s.expect(s.up() and s.has('the backup table did not write, nor erase again (') and
                     w.flash.loader() == ('A', '0x0'), f'{what}: the boot loader goes by it')


def menu_back(w, jbm, chip, what):
    """The restore, confirmed in the menu: at once on a chip JBM writes, whose backup table reads,
    else by the way back."""
    if chip == 'known' and w.flash.loader()[1] == 'backup' and w.flash.reads(BLOCK, BLOCK):
        before = w.flash.chip()
        s = w.start(RESTORE)
        s.expect(s.end == RESET and w.flash.wrote(before) == {1}, f'{what}: not restored')
        expect_vendor(w, jbm, what)
    else:
        ask_back(w, what)
        goes_back(w, jbm, what)


def case_torn_vendor(w):
    state = BLOCK + vendor_watch.INFO_OFFSET
    for chip in ('unlisted', 'known'):
        for jbm in PART:
            # The state's page, and the table's first: the boot loader goes by what is in them
            for off in (state, BLOCK):
                what = f'a chip {chip}, JBM in {jbm}, the page at {off:#x} torn'
                just_put(w, jbm, chip=chip)
                w.flash.tear(off)
                expect(w.flash.loader() == (jbm, 'backup'), f'{what}: not by the backup')
                for _ in back_cuts(w, jbm, what, int(off == state)):
                    pass
    torn_refused(w, state)


def case_torn_menu(w):
    state = BLOCK + vendor_watch.INFO_OFFSET
    for tables, model in WATCHES:
        for jbm in PART:
            for off in (state, BLOCK):
                what = f'{tables}, JBM in {jbm}, the page at {off:#x} torn'
                just_put(w, jbm, tables, model)
                w.flash.tear(off)
                ask_back(w, what)
                goes_back(w, jbm, what)
    for jbm in PART:
        what = f'JBM in {jbm}, a client let in before the restart'
        just_put(w, jbm)
        w.flash.tear(state)
        s = ask_back(w, what, RESTORE_CLIENT)
        s.expect(s.has('the client is allowed'), f'{what}: none is')
        goes_back(w, jbm, what)
        # What the way back refuses is said in the menu, once
        for more, off, why in ((('--disagree',), None, 'the two tables do not agree'),
                               (('--other', 'erased'), state,
                                "the vendor's other slot does not hold a program")):
            what = f'{more[-1]}, JBM in {jbm}'
            just_put(w, jbm, more=more)
            if off is not None:
                w.flash.tear(off)
            before = w.flash.chip()
            ask_back(w, what)
            only_read(w, f'Not restored: {why}.', 0, True, what)
            s = w.start()
            s.expect(s.up() and w.flash.chip() == before, f'{what}: written')


def torn_refused(w, state):
    """What the way back from a torn backup table refuses, and goes back from nothing else is
    wrong with."""
    taken = Flash(w.a.start_from, w.a.record).backup()
    unsure = 'JBM does not know which vendor slot it is in'
    begun = 'JBM has begun to take the watch over'
    for jbm in PART:
        def refused(what, why, prepare=None, came_from=None, more=(), torn=True, flags=BACKUP_ONLY):
            just_put(w, jbm, more=more, chip='unlisted')
            if prepare:
                prepare()
            if torn:
                w.flash.tear(state)
            w.flash.set_count(START_LIMIT)
            w.came_from = came_from
            only_read(w, f'Not restored: {why}.', flags, not flags & TAKEN_OVER,
                      f'{what}, JBM in {jbm}')
            w.came_from = None

        refused('both slots hold JBM', unsure, came_from=0)
        refused('neither slot holds JBM', unsure, came_from=simnand.SIZE // 2)
        refused('JBM again', "the vendor's other slot holds JBM too", more=('--other', 'jbm'))
        refused('nothing in it', "the vendor's other slot does not hold a program",
                more=('--other', 'erased'))
        for target in (JANUS_A, JANUS_B, TARGET['A']):
            refused(f'target {target} begun', begun, prepare=lambda: w.flash.begin(target))
        refused('a backup taken over', 'the two tables do not agree',
                prepare=lambda: w.flash.write(BLOCK, taken), flags=BACKUP_ONLY | TAKEN_OVER)
        off = w.flash.slot(other(jbm), w.flash.main())[0]
        refused('JBM in the slot to go back to', "the vendor's other slot is the one JBM is in",
                came_from=off, torn=False)


def put_block(w, block, torn=()):
    """The backup table's block made this, erased after it, and these pages of it not to read."""
    w.flash.write(BLOCK, block.ljust(BLOCK, b'\xff'))
    for page in torn:
        w.flash.tear(BLOCK + page * PAGE)


def updated_backup(w):
    """The backup table as the watch's own update writes it: out of a buffer that is not cleared, so
    that other bytes follow the table and the state on their last pages; and with another length of
    the image in each slot than 0x0 has, as an update that says how long its image is leaves it."""
    block = bytearray(w.flash.backup()[:TABLE_PAGES * PAGE])
    for at, end in ((vendor_watch.FTAB_SIZE, vendor_watch.INFO_OFFSET),
                    (vendor_watch.INFO_OFFSET + 8, len(block))):
        block[at:end] = some_code(end - at)
    for part in PART.values():
        struct.pack_into('<I', block, 0x1000 + (part - 2) * 512, 0x123400)
    return bytes(block)


def case_torn_pages(w):
    # JBM in slot A, which the boot loader starts by 0x0 where the backup is not there
    just_put(w, 'A')
    base = Flash(w.flash.path + '.base', w.a.record)
    w.flash.copy_to(base.path)
    table, pages = updated_backup(w), range(TABLE_PAGES)
    states = [('erased', (), ()), ('no page reads', pages, pages)]
    states += [(f'page {p} does not read', pages, (p,)) for p in pages]
    for order, name in ((pages, 'the first'), (pages[::-1], 'the last')):
        for n in range(1, TABLE_PAGES + 1):
            there = order[:n]
            states.append((f'{name} {n} pages there, page {there[-1]} torn', there, there[-1:]))
            if n < TABLE_PAGES:
                states.append((f'{name} {n} pages there', there, ()))
    for chip in ('unlisted', 'known'):
        for name, there, torn in states if chip == 'unlisted' else states[:2]:
            base.copy_to(w.flash.path)
            w.flash.play(chip)
            put_block(w, b''.join(table[p * PAGE:(p + 1) * PAGE] if p in there else b'\xff' * PAGE
                                  for p in pages), torn)
            w.flash.set_count(START_LIMIT)
            goes_back(w, 'A', f'a chip {chip}, {name}')
    base.remove()


def some_code(length):
    """Bytes that are no table's, nor erased, as a program's are."""
    return b''.join(struct.pack('<I', zlib.crc32(struct.pack('<I', i)) & 0x7f7f7f7f)
                    for i in range((length + 3) // 4))[:length]


def not_tables(table):
    """What the vendor of another watch may keep in the block, table being the one at 0x0: what it
    is, the block, and its pages that do not read."""
    # Its vectors, in the SRAM, then its code
    boot = struct.pack('<II', 0x20050000, 0x20020401) + some_code(0x10000 - 8)
    state, pages = vendor_watch.INFO_OFFSET, len(boot) // PAGE
    return (('a boot loader', boot, ()),
            ('a boot loader, its first page not reading', boot, (0,)),
            ('a boot loader, one page of it reading', boot, range(pages - 1)),
            ('a boot loader after an erased page', b'\xff' * PAGE + boot, ()),
            ("a boot loader from the state's page on", b'\xff' * state + boot, ()),
            ("a boot loader past the state's page", b'\xff' * (state + PAGE) + boot, ()),
            ('a boot loader behind a table', table.ljust(state + PAGE, b'\xff') + boot, ()),
            ('a table of another magic', b'SECF' + table[4:], ()),
            ('zeros', bytes(BLOCK), ()))


def case_not_a_table(w):
    why = "the backup table's block holds something else"
    said = f'jbm: JBM did not come up {START_LIMIT} times in a row, nothing written: {why} ('
    # A chip only read, then one JBM writes, whose menu's restore takes the same road. All of them
    # once, the first few from slot B and by that road too
    for (tables, model), chip, flags, kinds in (
            (WATCHES[1], 'unlisted', BACKUP_ONLY, {'A': None, 'B': 3}),
            (WATCHES[0], 'known', 0, {'A': 2, 'B': 1})):
        for jbm in PART:
            just_put(w, jbm, tables, model, chip=chip)
            main = w.flash.main()[:vendor_watch.FTAB_SIZE]
            # The boot loader of such a watch finds its slot in its own way
            w.came_from = w.flash.slot(jbm, main)[0]
            for name, block, torn in not_tables(main)[:kinds[jbm]]:
                what = f'{name}, a chip {chip}, JBM in {jbm}'
                w.power_off()
                put_block(w, block, torn)
                before = w.flash.chip()
                if chip == 'unlisted':
                    w.flash.set_count(START_LIMIT)
                else:
                    ask_back(w, what)
                s = only_read(w, f'Not restored: {why}.', flags, True, what)
                s.expect(s.has(said), f'{what}: the log does not say why')
                s.expect(w.flash.chip() == before and
                         w.flash.backup() == block.ljust(BLOCK, b'\xff'), f'{what}: written')
            w.came_from = None


def case_no_page(w):
    for tables, model, chip in (('promax', 'promax', 'known'),
                                *((*watch, 'unlisted') for watch in WATCHES)):
        for jbm in PART:
            what = f'{tables}, a chip {chip}, JBM in {jbm}'
            if chip == 'known':
                # The page was there: none of the starts before counts any more
                nobody_there(w, jbm)
            else:
                # Never was there: the watch is new, and the RAM still says that nobody is allowed
                just_put(w, jbm, tables, model, chip=chip)
            no_page_goes_back(w, jbm, what)
    os.remove(w.ram)


def nobody_there(w, jbm):
    """A watch JBM installs on, restarted from the web page, and no client allowed from then on: the
    board's RAM, kept, has that, whatever watch is made of the flash next."""
    w.ram = w.flash.path + '.ram'
    if os.path.exists(w.ram):
        os.remove(w.ram)
    just_put(w, jbm)
    s = w.start(LEAVE)
    s.expect(s.end == RESET and w.flash.count() == 0, 'not restarted by the page')


def no_page_goes_back(w, jbm, what):
    """Three starts that wait for a page that does not come, and the watch's own firmware is back."""
    before = w.flash.chip()
    for k in range(1, START_LIMIT + 1):
        s = w.start(NO_PAGE)
        s.expect(s.slot == jbm and s.end == RESET and w.flash.count() == k and
                 s.has(f'jbm: no web page in {PAGE_WAIT_S} s: this start counts'),
                 f'{what}: start {k} with no page not counted')
    expect(w.flash.chip() == before, f'{what}: a start with no page wrote')
    goes_back(w, jbm, what)


def only_read(w, why, flags, asks, what):
    """A start to the menu of a flash only read, or with flags 0 of one JBM writes, which says why
    and takes the restore or not, and writes nothing."""
    before = w.flash.chip()
    s = w.start(ONLY_READ)
    s.expect(s.up() and w.flash.chip() == before, f'{what}: not up, or written')
    view = re.search(r'view \d+ screen \d+ battery \d+ flags 0x(\w+) .* why \'(.*)\'', s.text)
    s.expect(view and int(view[1], 16) & (BACKUP_ONLY | NO_BACKUP | TAKEN_OVER) == flags and
             view[2] == why, f'{what}: the view is {view and view[0]}')
    for by in ('touched', 'asked'):
        shown = re.search(rf'^{by}$.*?^screen: (\w+)', s.text, re.M | re.S)
        s.expect(shown and shown[1] == ('restore_ask' if asks else 'menu'),
                 f'{what}: {by}, the screen is {shown and shown[1]}')
    return s


def case_not_back(w):
    nothing = 'JBM installs nothing on this flash.'
    for jbm in PART:
        for more, chip, why in (
                (('--other', 'erased'), 'unlisted', "the vendor's other slot does not hold a program"),
                (('--other', 'farsp'), 'unlisted', "the vendor's other slot does not hold a program"),
                (('--other', 'jbm'), 'unlisted', "the vendor's other slot holds JBM too"),
                (('--disagree',), 'unlisted', 'the two tables do not agree'),
                ((), 'unlisted-large', 'its flash is a chip JBM cannot write')):
            what = f'{" ".join((chip, *more))}, JBM in {jbm}'
            just_put(w, jbm, more=more, chip=chip)
            before = w.flash.chip()
            ask_back(w, what)
            s = only_read(w, f'Not restored: {why}.', BACKUP_ONLY, True, what)
            s.expect(s.slot == jbm and
                     s.has(f'jbm: JBM did not come up {START_LIMIT} times in a row, nothing '
                           f'written: {why} ('), f'{what}: the log does not say why')
            # Once: a client was there, and the count begins anew
            expect(w.flash.count() == 0, f'{what}: the count not cleared')
            only_read(w, nothing, BACKUP_ONLY, True, what)
            expect(w.flash.chip() == before, f'{what}: written')


def case_no_table(w):
    size = simnand.SIZE // BLOCK
    # Nothing there, or what no table is, as another manager of bad blocks may have left it
    for foreign in (False, True):
        for jbm in PART:
            what = f'no table of bad blocks, {"other data there" if foreign else "erased"}, JBM in ' \
                f'{jbm}'
            just_put(w, jbm, bbm=False)
            if foreign:
                for b in range(size - size // 32, size):
                    w.flash.write(b * BLOCK, struct.pack('<I', b) * (3 * PAGE // 4))
            s = only_read(w, 'JBM installs nothing on this flash.', BACKUP_ONLY, True, what)
            s.expect(s.has('nand_bbm: sim-nand has no table of bad blocks, and none is made'),
                     f'{what}: a flash device all the same')
            ask_back(w, what)
            goes_back(w, jbm, what)


def case_strange(w):
    for jbm in PART:
        what = f'JBM in {jbm}'
        just_put(w, jbm, 'strange', 'none')
        before = w.flash.chip()
        s = w.start(RESTORE)
        s.expect(s.end == RESET and w.flash.wrote(before) == {1}, f'{what}: not restored')
        expect_vendor(w, jbm, what)
        just_put(w, jbm, 'strange', 'none')
        w.flash.begin(JANUS_A)
        before = w.flash.chip()
        s = w.start(RESTORE_REFUSED)
        s.expect(s.up() and s.has("why 'The vendor's other slot is where JanusOS goes.'") and
                 w.flash.chip() == before, f'{what}: an install begun, and not refused')


def case_not_offered(w):
    w.flash.play('unlisted')
    s = only_read(w, 'The flash can only be backed up.', BACKUP_ONLY | TAKEN_OVER, False,
                  'taken over')
    s.expect(s.has('the web page asks to restore a watch taken over: refused'), 'not refused')
    w.expect_fixed('a menu')
    # Taken over by the backup alone, a record without anything in it: nothing else to go back to
    taken = w.flash.backup()
    for jbm in PART:
        just_put(w, jbm)
        w.flash.write(BLOCK, taken)
        w.flash.play('unlisted')
        w.flash.set_count(START_LIMIT)
        only_read(w, 'Not restored: the other JBM slot holds no JBM the record has.',
                  BACKUP_ONLY | TAKEN_OVER, False, f'the backup taken over, JBM in {jbm}')
    just_put(w, chip='no-size')
    s = only_read(w, 'The flash does not read: no backup, no restore.', BACKUP_ONLY | NO_BACKUP,
                  False, 'no size')
    s.expect(s.has('the web page asks to restore a flash that does not read: refused'),
             'not refused')


# ---- a watch JBM installs nothing on, and stays on

STAY = os.path.join(HERE, 'stay.bridge')
WAITS = os.path.join(HERE, 'waits.bridge')
LET_IN = os.path.join(HERE, 'let_in.bridge')
OFF = os.path.join(HERE, 'off.bridge')
OFF_REFUSED = os.path.join(HERE, 'off_refused.bridge')
RESTART = os.path.join(HERE, 'restart.bridge')
FULL = os.path.join(HERE, 'full.bridge')
# The bit of the boot state's word that says so (boot/include/boot/state.h)
STAY_BIT = 1 << 15
# Why JBM installs nothing: the tables, the model, the chip; and the slot JBM is in
STAYERS = {'model': ('unknown', 'stranger', 'known', 'A'),
           'flash': ('promax', 'promax', 'unlisted', 'B'),
           'unserving': ('promax', 'promax', 'known', 'A')}


def stays(w):
    word = w.flash.retained()[0]
    return word >> 16 == STATE_MAGIC and bool(word & STAY_BIT)


def set_stay(w):
    """The bit found by the next start, however it came there."""
    w.flash.set_count(0)
    w.flash.retain(w.flash.retained()[0] | STAY_BIT, *w.flash.retained()[1:])
    expect(stays(w), 'the bit is not where JBM has it')


def stayer(w, kind, page=False):
    """A watch of this kind that JBM was just put on, a client allowed; and gone since, or with page
    there again at every start. The slot JBM is in."""
    tables, model, chip, jbm = STAYERS[kind]
    if kind == 'unserving':
        w.programs = dict.fromkeys(PART, w.a.unserving)
    w.ram = None if page else w.flash.path + '.ram'
    if w.ram and os.path.exists(w.ram):
        os.remove(w.ram)
    just_put(w, jbm, tables, model, chip=chip)
    before = w.flash.chip()
    s = w.start(RESTART if page else LEAVE)
    s.expect(s.end == RESET and s.slot == jbm and w.flash.count() == 0 and stays(w),
             'a client allowed, and JBM does not stay')
    s.expect(w.flash.chip() == before, 'JBM stays by a write to the flash')
    return jbm


def nobody(w, jbm, count, what, script=WAITS):
    """A start that waits for a page that does not come, the count-th in a row: it stays counted, and
    ends as the script has it."""
    before = w.flash.chip()
    s = w.start(script)
    s.expect(s.slot == jbm and s.has('jbm: waiting for the web page, without an end') and
             not s.has('this start counts as one that failed') and not s.has('the watch restarts'),
             f'{what}: start {count} does not wait')
    s.expect(w.flash.count() == count and stays(w),
             f'{what}: {w.flash.count()} starts counted, not {count}, or the bit is gone')
    s.expect(w.flash.chip() == before, f'{what}: a start that waits wrote')
    return s


def back_for_good(w, jbm, what):
    goes_back(w, jbm, what)
    expect(not stays(w), f'{what}: the watch given back, and the bit still there')


def still_there(w, s, jbm, what):
    """The start s ended as its user asked: none that failed, and JBM is what starts next."""
    s.expect(s.slot == jbm and s.has('jbm: menu published') and w.flash.count() == 0 and stays(w) and
             w.flash.loader()[0] == jbm, f'{what}: JBM does not stay')


def case_stay_wait(w, kind):
    jbm = stayer(w, kind)
    s = nobody(w, jbm, 1, 'a page gone', STAY)
    s.expect(s.end == RESET and s.has('watchdog: gui has not checked in'), 'it did not hang')
    for k in range(2, START_LIMIT + 1):
        nobody(w, jbm, k, 'a page gone')
    back_for_good(w, jbm, 'a page gone')
    os.remove(w.ram)


def case_stay_client(w, kind):
    jbm = stayer(w, kind)
    for k in range(1, START_LIMIT):
        nobody(w, jbm, k, 'before a client')
    s = w.start(LET_IN)
    s.expect(s.up(), 'the client is not let in')
    still_there(w, s, jbm, 'a client let in')
    # It would be let in again by its key: sent away
    s = w.start(LEAVE)
    s.expect(s.end == RESET, 'not restarted by the page')
    still_there(w, s, jbm, 'the client gone')
    for k in range(1, START_LIMIT + 1):
        nobody(w, jbm, k, 'after a client')
    back_for_good(w, jbm, 'after a client')
    os.remove(w.ram)


def case_stay_off(w, kind):
    jbm = stayer(w, kind, page=True)
    before = w.flash.chip()
    for k in range(1, 11):
        if k % 2:
            s = powers_off(w, False, f'time {k}')
        else:
            s = w.start(RESTART)
            s.expect(s.end == RESET and s.has('jbm: the watch restarts'),
                     f'time {k}: not restarted from the menu')
        still_there(w, s, jbm, f'time {k}')
    expect(w.flash.chip() == before, 'an end from the menu wrote')


def case_stay_ram(w, kind):
    jbm = stayer(w, kind, page=True)
    before = w.flash.chip()
    for k in range(1, 6):
        s = w.start(RAM)
        s.expect(s.end == JANUS and s.has('jbm_ram: starting the program from RAM'),
                 f'program {k}: not started')
        still_there(w, s, jbm, f'program {k}')
    s = w.start()
    s.expect(s.up() and s.slot == jbm and w.flash.chip() == before, 'JBM not up, or written')


def case_stay_cut(w, kind):
    jbm = stayer(w, kind)
    nobody(w, jbm, 1, 'before the cut')
    w.power_off()
    # The board's RAM is kept all the same, which has that nobody is allowed
    expect(w.flash.count() == 0 and not stays(w), 'the count or the bit outlives the power')
    no_page_goes_back(w, jbm, 'the power gone')
    os.remove(w.ram)


def case_stay_restore(w, kind):
    chip = STAYERS[kind][2]
    # And where the backup table does not read, by the way back on any chip
    for torn in (False, True):
        what = f'the backup table {"torn" if torn else "whole"}'
        jbm = stayer(w, kind, page=True)
        if torn:
            w.flash.tear(BLOCK + vendor_watch.INFO_OFFSET)
        menu_back(w, jbm, chip, what)
        expect(not stays(w), f'{what}: the watch given back, and the bit still there')


def case_stay_not(w):
    # A client allowed sets none
    just_put(w)
    s = w.start()
    s.expect(s.up() and w.flash.count() == 0 and not stays(w), 'a model JBM knows: JBM stays')
    # Nobody allowed, and the bit found: on such a model; on a watch taken over; and on one whose flash
    # is only read, which JBM installs nothing on, but whose own firmware is gone
    for what, make in (('a model JBM knows', lambda: just_put(w)),
                       ('taken over', w.fresh),
                       ('taken over, the flash only read',
                        lambda: (w.fresh(), w.flash.play('unlisted')))):
        nobody_there(w, 'A')
        make()
        set_stay(w)
        s = w.start(NO_PAGE)
        s.expect(s.end == RESET and w.flash.count() == 1 and not stays(w) and
                 s.has(f'jbm: no web page in {PAGE_WAIT_S} s: this start counts'),
                 f'{what}: JBM stays')
    s = w.start(LET_IN)
    s.expect(s.up() and w.flash.count() == 0 and not stays(w), f'{what}: JBM stays with a client')
    os.remove(w.ram)
    # And JanusOS started without a word
    w.ram = None
    w.fresh()
    s = w.start(FULL)
    s.expect(s.end == JANUS, 'JanusOS not installed')
    set_stay(w)
    s = w.start()
    s.expect(s.end == JANUS and s.has('jbm: silent, starting JanusOS') and not stays(w),
             'JanusOS started, and the bit still there')


STAY_CASES = {'stay_wait': case_stay_wait, 'stay_client': case_stay_client, 'stay_off': case_stay_off,
              'stay_ram': case_stay_ram, 'stay_cut': case_stay_cut, 'stay_restore': case_stay_restore}


# ---- a JBM that ends as soon as its start is counted

def ends_early(w, elf):
    for jbm, stay in (('A', False), ('B', False), ('A', True)):
        what = f'JBM in {jbm}{", which stays" if stay else ""}'
        just_put(w, jbm)
        if stay:
            set_stay(w)
        w.programs[jbm] = elf
        before = w.flash.chip()
        for k in range(1, START_LIMIT + 1):
            s = w.start()
            s.expect(s.slot == jbm and s.end == RESET and w.flash.count() == k,
                     f'{what}: start {k} does not end counted')
            # The first that logs, right after the drivers of PRE_KERNEL_1
            s.expect(not s.has(' of JBM not yet up'), f'{what}: start {k} ends too late')
        expect(w.flash.chip() == before, f'{what}: a start that ended early wrote')
        goes_back(w, jbm, what)


def case_early_fault(w):
    ends_early(w, w.a.early_fault)


def case_early_spin(w):
    ends_early(w, w.a.early_spin)


def loads(w, what, script=RAM):
    """A start to the menu, a program loaded into RAM there and started: nothing written, and the
    starts that did not come up, the script's, not counted any more."""
    before = w.flash.chip()
    s = w.start(script)
    s.expect(s.end == JANUS and s.has('jbm_ram: starting the program from RAM'),
             f'{what}: the program not started')
    s.expect(w.flash.chip() == before, f'{what}: written')
    s.expect(w.flash.count() == 0, f'{what}: {w.flash.count()} starts still counted')


def case_ram(w):
    def on(what, backup=True):
        before = w.flash.chip()
        loads(w, what)
        loads(w, f'{what}, again')
        if backup:
            loads(w, f'{what}, after a backup', RAM_BACKUP)
        s = w.start()
        s.expect(s.up() and w.flash.chip() == before, f'{what}: not as before')

    on('a watch taken over')
    just_put(w)
    on('one not taken over')
    just_put(w, 'B', 'unknown', 'none')
    on('one JBM does not know')
    just_put(w, 'B', chip='unlisted')
    on('a chip only read')
    just_put(w, chip='no-size')
    on('a flash that does not read', backup=False)


# ---- powering off, on a watch of JBM's only: another might not turn on again

# The models JBM knows, each with its own tables
KNOWN = ('promax', 'promaxplus', 'ultra3')
NOT_OFF = 'Not powered off: this watch might not turn on again.'


def powers_off(w, may, what):
    """A start to the menu, powering off asked for: done if it may be, else refused, the web page and
    the menu told, and the watch restarted from there."""
    s = w.start(OFF if may else OFF_REFUSED)
    s.expect(s.end == RESET and s.has('jbm: menu published'), f'{what}: not ended from the menu')
    s.expect(s.has('board: power off') == may and s.has('jbm: powering off') == may and
             s.has('link: answer 10: 0') == may and s.has('jbm: power off refused: ') != may,
             f'{what}: {"not " if may else ""}powered off')
    s.expect(may or s.has(f"why '{NOT_OFF}'") and s.has('jbm: the watch restarts'),
             f'{what}: refused without a word, or not restarted')
    return s


def case_off(w):
    taken = Flash(w.a.start_from, w.a.record)
    for tables in KNOWN:
        just_put(w, 'A', tables, tables)
        powers_off(w, True, f'just put on, {tables}')
    just_put(w, 'A', 'unknown', 'stranger')
    powers_off(w, False, 'a model JBM does not know')
    just_put(w)
    w.flash.play('unlisted')
    powers_off(w, False, 'a model JBM knows, the flash only read')
    just_put(w)
    w.flash.tear(0)
    w.flash.tear(BLOCK)
    w.first = w.flash.first()
    powers_off(w, False, 'neither table reads, and nothing else says whose it is')
    just_put(w, chip='no-size')
    powers_off(w, False, 'a flash that does not read')

    w.fresh()
    powers_off(w, True, 'taken over')
    w.fresh()
    w.flash.play('unlisted')
    powers_off(w, True, 'taken over, the flash only read')
    for jbm, tables, more in (('A', 'old_a', 'erased'), ('B', 'old_b', 'jbm')):
        just_put(w, jbm, tables, 'none', more=('--other', more))
        for at in (DEVINFO, w.a.record):
            w.flash.write(at, taken.read(at, BLOCK))
        powers_off(w, True, f'in the old places, {tables}')


# ---- the charger, set up on a watch of JBM's, else left as it was found

# R00 to R0B with the screen lit, but for R08, the input's: as JBM sets them up, and as the chip
# powers on (tests/charger/main.c)
CHARGER_SET = 'af 07 00 f5 c8 1a 40 b6 .. 40 e4 00'
CHARGER_FOUND = '9f ac 0f 91 a3 7a c0 37 .. 00 e0 00'


SCREEN_ON = 'jbm: display on'
SET_UP = 'charger: set up: '
DARK_MA = 'jbm: charge current set to 96 mA, the screen off'
LIT_MA = 'jbm: charge current set to 8 mA, the screen on'


def in_order(s, lines, what):
    """The first of each of lines is there, one after the other."""
    order = [s.text.find(line) for line in lines]
    s.expect(-1 not in order and order == sorted(order), f'{what}: not in order: {lines}, {order}')


def looked_once(s, what, silent=False):
    """The regions listed once; the model looked for once, the screen on by then: it may take
    seconds on a watch. And not at all in a silent start."""
    # A flash only read has no device for them, which is found out once too
    s.expect(len(re.findall('jbm: (?:region ftab: |no ftab region )', s.text)) == 1,
             f'{what}: the regions not listed once')
    # The table at 0x0, read or not, is the first it says something of on every flash
    looked = s.text.count('jbm: ftab: ')
    if silent:
        s.expect(not looked and not s.has('jbm: model ') and not s.has(SCREEN_ON),
                 f'{what}: not without a word, or the model looked for')
        return
    s.expect(looked == 1, f'{what}: the model looked for {looked} times')
    in_order(s, (SCREEN_ON, 'jbm: ftab: ', 'jbm: model '), what)


def charger_is(w, ours, what):
    """A start to the menu: the charger set up if ours, before the screen on a watch 'taken' over,
    after the model on one of a 'model' JBM knows; else never written to."""
    s = w.start(CHARGER)
    s.expect(s.up(), f'{what}: not up')
    looked_once(s, what)
    if ours == 'taken':
        in_order(s, (SET_UP, DARK_MA, SCREEN_ON, LIT_MA), what)
    elif ours == 'model':
        in_order(s, (SCREEN_ON, 'jbm: model ', SET_UP, LIT_MA), what)
        s.expect(not s.has(DARK_MA), f'{what}: a current set before the charger was')
    else:
        s.expect(re.findall(r'the charger is left as it was found: (.*)', s.text) not in ([], ['']),
                 f'{what}: no reason in the log')
    regs = re.search(r'^charger: regs ([0-9a-f ]+), (\d+) writes$', s.text, re.M)
    s.expect(regs, f'{what}: no registers')
    print(f'{what}: {regs[0]}')
    s.expect(re.fullmatch(CHARGER_SET if ours else CHARGER_FOUND, regs[1]) and
             (int(regs[2]) > 0) == bool(ours), f'{what}: the charger is {"not " if ours else ""}set up')
    s.expect(s.text.count('jbm: the charger is left as it was found: ') == (0 if ours else 1),
             f'{what}: the log says else')
    s.expect(ours or not s.has('charge current'), f'{what}: a current said to be set, or not')
    return s


def case_charger(w):
    taken = Flash(w.a.start_from, w.a.record)
    state = BLOCK + vendor_watch.INFO_OFFSET
    for tables in KNOWN:
        just_put(w, 'A', tables, tables)
        charger_is(w, 'model', f'just put on, {tables}')
    just_put(w, 'A', 'unknown', 'stranger')
    charger_is(w, None, 'a model JBM does not know')
    just_put(w)
    w.flash.play('unlisted')
    charger_is(w, None, 'a model JBM knows, the flash only read')
    # The first page of each, which JBM does not read, and the boot loader does all the same
    just_put(w)
    w.flash.tear(0)
    w.flash.tear(BLOCK)
    w.first = w.flash.first()
    charger_is(w, None, 'neither table reads, and nothing else says whose it is')
    # Nor the boot record: a watch may have been taken over, but nothing says so
    just_put(w, chip='no-size')
    charger_is(w, None, 'a flash that does not read')

    # Taken over: without a word, the charger set up before JanusOS is started
    w.fresh()
    s = w.start(FULL)
    s.expect(s.end == JANUS, 'JanusOS not installed')
    looked_once(s, 'the install')
    in_order(s, (SET_UP, DARK_MA, SCREEN_ON, LIT_MA), 'the install')
    s = w.start()
    s.expect(s.end == JANUS, 'JanusOS not started')
    looked_once(s, 'a silent start', silent=True)
    in_order(s, ('charger: found: ', SET_UP, DARK_MA, 'jbm: silent, starting JanusOS'),
             'a silent start')
    w.fresh()
    charger_is(w, 'taken', 'taken over')
    w.fresh()
    w.flash.play('unlisted')
    charger_is(w, 'taken', 'taken over, the flash only read')
    for off, what in (((0,), 'the table at 0x0'), ((state,), 'the backup'), ((0, state), 'both')):
        w.fresh()
        # Read only, so that JBM does not write the backup again first
        w.flash.play('unlisted')
        for at in off:
            w.flash.tear(at)
        w.first = w.flash.first()
        charger_is(w, 'taken', f'taken over, {what} lost, with its record')
    # In the old places; and one that the table at 0x0 runs slot B of, which JBM installs nothing on
    for jbm, tables, more in (('A', 'old_a', 'erased'), ('B', 'old_b', 'jbm')):
        just_put(w, jbm, tables, 'none', more=('--other', more))
        for at in (DEVINFO, w.a.record):
            w.flash.write(at, taken.read(at, BLOCK))
        charger_is(w, 'taken', f'in the old places, {tables}')


# ---- a JBM for another kind of watch

def case_unserving(w):
    w.programs = dict.fromkeys(PART, w.a.unserving)
    for model, name in (('promax', 'HK10 Pro Max'), ('promaxplus', 'HK10 Pro Max+')):
        for jbm in PART:
            what = f'{name}, JBM in {jbm}'
            just_put(w, jbm, model, model)
            before = w.flash.chip()
            s = w.start(UNSERVED)
            s.expect(s.up() and s.has('model unknown, program') and
                     s.has(f"why '{name} needs a boot manager of its own.'"), f'{what}: not said')
            charger_is(w, None, what)
            powers_off(w, False, what)
            expect(w.flash.chip() == before, f'{what}: written')
            w.flash.set_count(START_LIMIT)
            goes_back(w, jbm, what)
            just_put(w, jbm, model, model)
            s = w.start(RESTORE)
            s.expect(s.end == RESET and s.has(f'done, slot {other(jbm)} runs'), f'{what}: not restored')
            expect_vendor(w, jbm, what)


# ---- the takeover, the table at 0x0 the watch's own for good

# The watches: the tables, and the slot the watch's own update put JBM into
TAKES = {'a': ('promax', 'A'), 'b': ('promax', 'B'),
         'plus_a': ('promaxplus', 'A'), 'plus_b': ('promaxplus', 'B'),
         'ultra3_a': ('ultra3', 'A'), 'ultra3_b': ('ultra3', 'B')}


def to_take(w, tables, jbm):
    """FLASH made a watch of tables JBM was just put on, into slot jbm: a copy of it, and that JBM."""
    just_put(w, jbm, tables, tables)
    base = Flash(w.flash.path + '.base', w.a.record)
    w.flash.copy_to(base.path)
    return base, w.flash.read(w.flash.slot(jbm)[0], PAGE)


def expect_starts(w, program, what):
    """What the boot loader starts is all of program."""
    slot, which = w.flash.loader()
    table = w.flash.backup() if which == 'backup' else w.flash.main()
    length, = struct.unpack_from('<I', table, 0x1000 + (PART[slot] - 2) * 512)
    off, _ = w.flash.slot(slot)
    expect(w.flash.reads(off, PAGE) and w.flash.read(off, PAGE) == program and length >= PAGE,
           f'{what}: the boot loader starts slot {slot}, by the {which} table, no whole JBM')


def cut_start(w, base, n, script, reset=False):
    """A start from the flash file base, cut short by the power or a reset in its n-th write or
    erase; what it was cut in, once for each state of the watch that may leave: the backup table's
    block as the fake NAND has it, and where the boot loader may make something else of it, that
    too. FLASH is as the next of them only after the caller is done with the last."""
    base.copy_to(w.flash.path)
    w.handed = None
    (w.flash.reset_at if reset else w.flash.cut_at)(n)
    s = w.start(script)
    at = re.search(r'nand: (power cut (?:writing|erasing) .*)$', s.text, re.M)
    s.expect(s.end == (RESET if reset else CUT) and at, f'not cut in write {n}')
    what = f'{"reset" if reset else "cut"} {n}, {at[1]}'
    table = None
    if at[1] == 'power cut erasing block 1':
        # Not begun as far as the boot loader sees, and nothing the ECC would let through
        table = base.backup()
    elif at[1] == f'power cut writing block 1 page {vendor_watch.INFO_OFFSET // PAGE}':
        # The state's magic not in yet
        table = w.flash.backup()[:vendor_watch.INFO_OFFSET].ljust(BLOCK, b'\xff')
    left = Flash(f'{base.path}.left', w.a.record)
    w.flash.copy_to(left.path)
    print(what)
    yield what, s
    if table is not None and table != b'\xff' * BLOCK:
        left.copy_to(w.flash.path)
        w.handed = None
        if at[1].endswith('erasing block 1'):
            w.flash.left(table)
        else:
            w.flash.write(BLOCK, table)
        what += f', then by the {w.flash.loader()[1]} table'
        print(what)
        yield what, s
    left.remove()


def sound(w, program, what):
    """A watch taken over, whatever happened to it on the way, has all that JBM falls back on, and
    JanusOS goes in and starts."""
    r = w.flash.record()['A']
    expect(r['confirmed'] and not r['abandoned'],
           f'{what}: JBM A is {"given up" if r["abandoned"] else "not confirmed"} in the record')
    expect_backup(w, 'A')
    expect(w.flash.taken() and w.flash.read(w.flash.jbm_slots['A'][0], PAGE) == program,
           f'{what}: slot A is not the JBM that took the watch over')
    w.fix()
    update(w, 'B')
    way_back(w, what)
    s = w.start(FULL)
    s.expect(s.end == JANUS, f'{what}: JanusOS not installed and started')


def takes_over(w, program, what):
    """The next start goes on with the takeover by itself once anything was begun, else, or if it
    is over, the menu's install asks for it; and it comes to its end."""
    r = w.flash.record()['A']
    on = r is not None and not (r['confirmed'] and w.flash.taken())
    s = w.start(TAKE_ON if on else TAKE)
    s.expect(s.end == UP and w.flash.taken(), f'{what}: the takeover does not go on')
    sound(w, program, what)


def table_writes(jbm):
    """The takeover's writes and erases of the backup table's block, and the record's last word."""
    first = BEFORE_TABLE[jbm] + 1
    return range(first, first + TABLE_WRITES + 1)


def case_take_cut(w, tables, jbm, part):
    base, program = to_take(w, tables, jbm)
    writes = table_writes(jbm)
    cuts = {'first': range(1, writes[0]), 'table': writes[:4], 'last': writes[4:]}[part]
    for n in cuts:
        for what, s in cut_start(w, base, n, TAKE):
            s.expect(not s.has(TAKEN), f'{what}: after the takeover')
            s.expect(bool(re.search(r'\bblock 1\b', what)) == (writes[0] <= n < writes[-1]),
                     f'{what}: not the write it was to be')
            expect_starts(w, program, what)
            takes_over(w, program, what)
    if part == 'last':
        # No write of the takeover left out: the next one is the install's own
        for what, s in cut_start(w, base, writes[-1] + 1, TAKE):
            s.expect(s.has(TAKEN), f'{what}: before the end of the takeover')
            expect_starts(w, program, what)
    base.remove()


def seen_as(w):
    """All the next start goes by: what the boot loader starts, the backup table if it reads, the
    rest of the chip, what is retained. A backup table that does not read is erased before it is
    written, whatever is left in its block."""
    f = w.flash
    slot, which = f.loader()
    table = f.backup()
    good = f.reads(BLOCK, BLOCK) and vendor_watch.effective(f.main(), table)[1] == 'backup'
    with f.nand() as n:
        chip = [(p, n.page(p), n.reads(p)) for p in range(simnand.PAGES)
                if n.is_written(p) and p * PAGE // BLOCK != 1]
    return slot, which, f.slot(slot), table if good else None, tuple(chip), f.retained()


def case_take_again(w, tables, jbm, third):
    base, program = to_take(w, tables, jbm)
    again = Flash(w.flash.path + '.again', w.a.record)
    seen, tries = set(), 0
    for n in table_writes(jbm)[:TABLE_WRITES][third::3]:
        for what, _ in cut_start(w, base, n, TAKE):
            w.flash.copy_to(again.path)
            # The next start writes the table's block and the record's last word, no more
            for m in range(1, TABLE_WRITES + 2):
                for then, _ in cut_start(w, again, m, TAKE_ON):
                    tries += 1
                    expect_starts(w, program, f'{what}; {then}')
                    now = seen_as(w)
                    if now not in seen:
                        seen.add(now)
                        takes_over(w, program, f'{what}; {then}')
            # For cut_start() to have the other state it may have left
    print(f'boot_chain: {tries} second tries cut, {len(seen)} states of the watch gone on from')
    base.remove()
    again.remove()


def case_take_reset(w, tables, jbm):
    base, program = to_take(w, tables, jbm)
    seen = set()
    writes = table_writes(jbm)
    for n in writes:
        for what, _ in cut_start(w, base, n, TAKE, reset=True):
            expect_starts(w, program, what)
            now = seen_as(w)
            if now not in seen:
                seen.add(now)
                takes_over(w, program, what)
    # The same again in each start: the erase, a page of the table, its state
    for m in (1, 2, TABLE_WRITES):
        for what, _ in cut_start(w, base, writes[0] + m - 1, TAKE, reset=True):
            for k in range(1, START_LIMIT + 1):
                w.flash.reset_at(m)
                s = w.start()
                s.expect(s.end == RESET and s.has('nand: power cut') and w.flash.count() == k,
                         f'{what}: start {k} not reset in its write {m}')
                expect_starts(w, program, f'{what}, start {k}')
            # The start past the limit writes nothing, and has no restore: the takeover is begun
            s = only_read(w, "The watch's backup boot table could not be set right.", TAKEN_OVER,
                          False, what)
            s.expect(s.has('the backup left as it is'), f'{what}: not past the limit')
            takes_over(w, program, what)
            break
    base.remove()


def case_take_bad(w, tables, jbm):
    base, program = to_take(w, tables, jbm)
    for n in table_writes(jbm)[:TABLE_WRITES]:
        base.copy_to(w.flash.path)
        w.handed = None
        w.flash.fail_at(n)
        s = w.start(TAKE)
        what = f'write {n} failed'
        s.expect(s.end == UP and s.has(TAKEN) and s.has('nand: block 1 goes bad'),
                 f'{what}: not taken over')
        swaps = w.flash.swaps()
        s.expect(swaps and list(swaps[1]) == [1], f'{what}: swapped are {swaps}')
        print(f'{what}: block 1 is at {swaps[1][1]}')
        expect_starts(w, program, what)
        sound(w, program, what)
    base.remove()


def case_take_wrong(w, tables, jbm):
    base, program = to_take(w, tables, jbm)
    seen = set()
    for page, byte in WRONG:
        what = f'page {page} byte {byte:#x} wrong'
        base.copy_to(w.flash.path)
        w.power_off()
        w.flash.wrong_at(page, byte)
        s = w.start(TAKE_FAILS)
        s.expect(s.has('boot: writing the backup table: -5') and not s.has(TAKEN),
                 f'{what}: not seen')
        gone_wrong(w, s, page, byte, what)
        w.power_off()
        expect_starts(w, program, what)
        now = seen_as(w)
        if now not in seen:
            seen.add(now)
            takes_over(w, program, what)
    base.remove()


def case_take_hangs(w, tables, jbm, half):
    base, program = to_take(w, tables, jbm)
    good = w.programs
    for n in range(1, BEFORE_TABLE[jbm] + 1)[half::2]:
        for what, _ in cut_start(w, base, n, TAKE):
            begun = w.flash.record()['A'] is not None
            expect(begun == (n > 3), f'{what}: the record')
            before = w.flash.chip()
            w.programs = dict.fromkeys(PART, w.a.stalled)
            for k in range(START_LIMIT):
                hang(w, w.flash.loader()[0], k + 1)
            s = w.start()
            if begun:
                s.expect(s.end == RESET and w.flash.chip() == before and
                         s.has(f'jbm: JBM did not come up {START_LIMIT} times in a row, nothing '
                               'written: JBM has begun to take the watch over ('),
                         f'{what}: the way back not refused, or written')
                w.programs = good
                w.power_off()
                expect_starts(w, program, what)
                takes_over(w, program, what)
            else:
                s.expect(s.end == RESET and w.flash.wrote(before) == {1}, f'{what}: no way back')
                expect_vendor(w, jbm, what)
            w.programs = good
    base.remove()


# ---- a watch taken over, and what its slot A and its backup table go through

def case_table_lost(w, slot):
    if slot != w.at:
        update(w, slot)
    w.fix('A')
    base = Flash(w.flash.path + '.base', w.a.record)
    w.flash.copy_to(base.path)
    info = vendor_watch.INFO_OFFSET
    table = w.flash.backup()

    def with_state(magic, target):
        t = bytearray(table)
        struct.pack_into('<IB', t, info, magic, target)
        return bytes(t)

    def without(page):
        return table[:page * PAGE] + b'\xff' * PAGE + table[(page + 1) * PAGE:]

    lost = [('erased', b'\xff' * BLOCK, None, '0x0')]
    for page in range(info // PAGE + 1):
        lost.append((f'page {page} torn', table, page, 'backup'))
    # The boot loader finds the magic of a page torn, or does not
    lost += [('page 0 gone', without(0), None, '0x0'), ('no state', without(info // PAGE), None, '0x0'),
             ("the state's magic wrong", with_state(0, 1), None, '0x0'),
             ('a state of no slot', with_state(vendor_watch.FTAB_MAGIC, 3), None, 'backup')]
    for what, data, page, by in lost:
        base.copy_to(w.flash.path)
        w.handed = None
        w.flash.write(BLOCK, data)
        if page is not None:
            w.flash.tear(BLOCK + page * PAGE)
        start = 'A' if by == '0x0' else slot
        expect(w.flash.loader() == (start, by) and w.flash.whole(start),
               f'{what}: the boot loader starts {w.flash.loader()}')
        s = w.settle()
        s.expect(s.slot == slot, f'{what}: JBM {slot} does not run')
        expect_backup(w, slot)
        w.expect_fixed(what)
        nothing_more(w, slot)
    base.remove()


def case_self_wrong(w):
    """The new JBM confirmed on its trial, and the backup table to run it goes in wrong: slot A starts,
    by 0x0, and writes it again."""
    receive(w, w.to)
    base = Flash(w.flash.path + '.base', w.a.record)
    w.flash.copy_to(base.path)
    for page, byte in WRONG:
        what = f'page {page} byte {byte:#x} wrong'
        base.copy_to(w.flash.path)
        w.handed = w.to
        w.flash.wrong_at(page, byte)
        s = w.start()
        s.expect(s.slot == w.to and s.up() and
                 s.has(f'jbm_self: JBM {w.to} confirmed, the backup table not switched (-5)'),
                 f'{what}: not seen')
        gone_wrong(w, s, page, byte, what)
        w.expect_fixed(what)
        w.power_off()
        s = w.settle()
        s.expect(s.slot == w.to, f'{what}: JBM {w.to} does not run')
        expect_backup(w, w.to)
        w.expect_fixed(what)
        nothing_more(w, w.to)
    way_back(w, 'after the last of them')
    base.remove()


def same_as_b(w):
    """Slot A, which the boot loader starts without a backup table, holds B's JBM, confirmed."""
    a, b = w.flash.record()['A'], w.flash.record()['B']
    expect(w.flash.whole('A') and a['confirmed'] and (a['len'], a['crc']) == (b['len'], b['crc']),
           'slot A does not hold slot B\'s JBM')


def run_b(w):
    """B running, by an update if it was A."""
    if w.at == 'A':
        update(w, 'B')


def into_a_cut(w):
    """B running, an update into slot A cut as it comes in: slot A holds no JBM. A copy of FLASH."""
    run_b(w)
    w.flash.cut_at(4)
    s = w.start(UPDATE)
    s.expect(s.end == CUT and not w.flash.whole('A') and w.flash.loader() == ('B', 'backup'),
             'the update into slot A not cut as it came in')
    base = Flash(w.flash.path + '.base', w.a.record)
    w.flash.copy_to(base.path)
    return base


def mended(w, what):
    """The next start has slot B's JBM in slot A too, and the one after has nothing left to do; an
    update goes into the slot that does not run, and from a JBM there that hangs the watch goes
    back. Which of the two runs is all the same where the backup table had to be written: they hold
    the same."""
    w.settle()
    slot, _ = w.flash.loader()
    print(f'{what}: slot {slot} runs')
    expect_backup(w, slot)
    same_as_b(w)
    nothing_more(w, slot)
    update(w, other(slot))
    w.fix()
    way_back(w, what)


def case_mend(w):
    base = into_a_cut(w)
    backup = w.flash.backup()
    for n in range(1, MOST_WRITES):
        base.copy_to(w.flash.path)
        w.handed = None
        w.flash.cut_at(n)
        s = w.start()
        s.expect(w.flash.backup() == backup and w.flash.loader() == ('B', 'backup') and
                 w.flash.whole('B'), f'write {n}: slot B, or the backup table, was written')
        if s.end != CUT:
            break
        what = f'cut {n}, ' + re.search(r'nand: (power cut .*)$', s.text, re.M)[1]
        print(what)
        mended(w, what)
    # PREPARED, the slot's block, the three pages of a JBM of 5000 bytes, IMAGE_OK, CONFIRMED
    s.expect(s.up() and n - 1 == LEAST_RECEIVE + 1, f'{n - 1} writes and erases')
    mended(w, 'not cut')
    base.remove()


def case_mend_torn(w):
    base = into_a_cut(w)
    base.tear(BLOCK + vendor_watch.INFO_OFFSET)
    expect(base.loader() == ('B', 'backup'), 'the boot loader does not go by a table torn')
    # Slot A's as in case_mend(), then the table's
    seen = set()
    for n in range(1, LEAST_RECEIVE + 1 + TABLE_WRITES + 1):
        for what, _ in cut_start(w, base, n, MENU):
            slot, which = w.flash.loader()
            expect(w.flash.whole(slot), f'{what}: slot {slot} starts by the {which} table, no JBM')
            now = seen_as(w)
            if now not in seen:
                seen.add(now)
                mended(w, what)
    base.copy_to(w.flash.path)
    mended(w, 'not cut')
    base.remove()


def case_mend_hangs(w):
    good = w.programs['A']
    # B hangs before it can put right what an update cut left in slot A: no way back to that
    base = into_a_cut(w)
    before = w.flash.chip()
    w.programs['B'] = w.a.stalled
    for k in range(START_LIMIT + 1):
        s = hang(w, 'B', k + 1)
    s.expect(s.has('nothing written: the other JBM slot holds no JBM the record has (') and
             w.flash.chip() == before, 'gone back to a slot A cut in an update, or written')
    w.programs['B'] = good
    w.power_off()
    mended(w, 'after a B that hung')
    base.remove()
    w.fresh()
    run_b(w)
    backup = w.flash.backup()
    w.programs['A'] = w.a.stalled
    receive(w, 'A')
    before = w.flash.chip()
    hang(w, 'A', 1)
    expect(w.flash.chip() == before, 'a start on trial that hung wrote')
    s = w.start()
    s.expect(s.slot == 'B' and s.by == 'backup' and s.up() and
             s.has('jbm_self: the new JBM A did not come up, given up'), 'JBM B not up after it')
    expect(w.flash.backup() == backup, 'the backup table was written')
    same_as_b(w)
    nothing_more(w, 'B')
    w.programs['A'] = good
    update(w, 'A')


# Where the device info is, in the watch's layout
DEVINFO = 0x2e80000


def cmd_take_old(w, slot):
    taken = Flash(w.a.start_from, w.a.record)
    just_put(w, 'A', 'old_a', 'none', more=('--other', 'erased'))
    for off in (DEVINFO, w.a.record):
        w.flash.write(off, taken.read(off, BLOCK))
    expect(w.flash.taken(), 'not a watch in the old places: --jbm-slots is to say them')
    expect_backup(w, 'A')
    nothing_more(w, 'A')
    if slot == 'B':
        update(w, 'B')
        older_in_b(w)
        nothing_more(w, 'B')


def older_in_b(w):
    """What the update put into slot B made another JBM than the next one brings, with a version, by
    which it is gone back to: its bytes, and the CRC the record has of them."""
    off, _ = w.flash.jbm_slots['B']
    data = bytearray(w.flash.read(off, w.flash.record()['B']['len']))
    version = b'Janus Boot Manager 0.0.0-0123456\0'
    data[8:8 + len(version)] = version
    pages = bytearray(w.flash.read(w.a.record, BLOCK))
    for at in range(0, BLOCK, PAGE):
        f = list(RECORD.unpack_from(pages, at))
        if f[0] == RECORD_MAGIC and (f[2], f[4]) == (IMAGE_OK, TARGET['B']):
            f[9] = zlib.crc32(data)
            page = RECORD.pack(*f)
            pages[at:at + len(page)] = page[:-4] + struct.pack('<I', zlib.crc32(page[:-4]))
    w.flash.write(off, bytes(data))
    w.flash.write(w.a.record, bytes(pages))
    expect(w.flash.whole('B') and w.flash.record()['B']['confirmed'], 'slot B is no JBM of its own')


def case_old_unknown(w):
    taken = Flash(w.a.start_from, w.a.record)
    devinfo, record = (taken.read(off, BLOCK) for off in (DEVINFO, w.a.record))
    why = 'Its partition table is not one JBM knows.'
    for begun in (True, False):
        what = f'{"with" if begun else "no"} record'
        just_put(w, 'B', 'old_b', 'none', more=('--other', 'jbm'))
        w.flash.write(DEVINFO, devinfo)
        if begun:
            w.flash.write(w.a.record, record)
        before = w.flash.chip()
        s = w.start(NOTHING)
        s.expect(s.up() and s.slot == 'B' and s.has(f"why '{why}'") and
                 s.text.count('the package is refused') == 2, f'{what}: not refused')
        s.expect(not s.has('jbm_takeover: taking'), f'{what}: a takeover')
        s = w.start(RESTORE_REFUSED)
        s.expect(s.up(), f'{what}: the restore not refused')
        # Put there by an update of the old JBM's, on trial
        w.handed = 'A'
        s = w.start()
        s.expect(s.slot == 'A' and s.by == 'handoff' and s.up(), f'{what}: not on trial')
        w.power_off()
        good, w.programs = w.programs, dict.fromkeys(PART, w.a.stalled)
        for k in range(START_LIMIT + 1):
            s = hang(w, 'B', k + 1)
        s.expect(s.has('times in a row, nothing written: '), f'{what}: the way back not refused')
        w.programs = good
        expect(w.flash.chip() == before, f'{what}: written')


def case_old_kept(w):
    base = Flash(w.flash.path + '.base', w.a.record)
    w.flash.copy_to(base.path)
    state = BLOCK + vendor_watch.INFO_OFFSET
    table = w.flash.backup()
    # Its slot as large as the watch's own firmware has one: a table that reads, and is not JBM's
    none = bytearray(table)
    struct.pack_into('<I', none, 4 + 16 * PART[w.at] + 4, 0x389000)
    lost = (('erased', b'\xff' * BLOCK, None), ('its state torn', table, state),
            ('its first page torn', table, BLOCK), ('of no slot of JBM\'s', bytes(none), None))
    for name, data, tear in lost:
        for begun in (True, False):
            what = f'the backup {name}, {"with" if begun else "no"} record'
            base.copy_to(w.flash.path)
            w.power_off()
            w.flash.write(BLOCK, data)
            if tear is not None:
                w.flash.tear(tear)
            if not begun:
                w.flash.write(w.a.record, b'\xff' * BLOCK)
            started, _ = w.flash.loader()
            left = Flash(w.flash.path + '.left', w.a.record)
            w.flash.copy_to(left.path)
            # The way back first: into the other JBM's slot if there is one, else nothing is written
            w.flash.set_count(START_LIMIT)
            if begun and w.at == 'B':
                s = w.start()
                s.expect(s.slot == started and s.end == RESET, f'{what}: no way back')
                expect_backup(w, other(started))
            else:
                backup = w.flash.backup()
                s = only_backup_left(w, what)
                s.expect(s.slot == started and w.flash.backup() == backup,
                         f'{what}: the way back wrote')
                why = 'the other JBM slot holds no JBM the record has' if begun else \
                    'the backup table does not read, and neither JBM slot holds this JBM'
                s.expect(s.has(f'nothing written: {why} ('), f'{what}: why nothing was written not said')
            left.copy_to(w.flash.path)
            w.power_off()
            s = w.start()
            s.expect(not s.has('jbm_takeover: taking') and not s.has('the takeover was cut') and
                     not s.has('jbm: stopped, '), f'{what}: a takeover, or an error')
            s = w.settle()
            # By the record the newest JBM of all, else the one that started
            s.expect(s.slot == (w.at if begun else started), f'{what}: JBM {s.slot} runs')
            expect_backup(w, s.slot)
            expect(w.flash.whole('A') and w.flash.record()['A']['confirmed'],
                   f'{what}: slot A is not a whole JBM, confirmed')
            nothing_more(w, s.slot)
            update(w, other(s.slot))
            w.fix()
            way_back(w, what)
            s = w.start(FULL)
            s.expect(s.end == JANUS, f'{what}: JanusOS not installed and started')
            left.remove()
    base.remove()


def case_janus_cut(w):
    """JanusOS over the older of two, cut in each write and erase: the other one starts while /sys is
    its own, else the menu comes up; and the next install goes in."""
    code = OLD_CODE if w.flash.jbm_slots == OLD_SLOTS else CODE
    targets = {'A': JANUS_A, 'B': JANUS_B}

    def whole(slot):
        """Whether slot holds the JanusOS the record has in it, and /sys what goes with it."""
        r = w.flash.record(targets)[slot]
        return r is not None and r['ok'] and not r['abandoned'] and \
            all(w.flash.reads(off, n) and zlib.crc32(w.flash.read(off, n)) == crc
                for off, n, crc in ((code[slot], r['len'], r['crc']), (SYS, *r['sys'])))

    def starts(slot, what):
        """JanusOS started from slot, whole there; and come up."""
        s = w.start()
        s.expect(s.end == JANUS and s.has(f'boot: trial janus {slot}') and whole(slot),
                 f'{what}: JanusOS {slot} not started, or not whole')
        w.power_off()

    def install(slot, what):
        w.flash.set_recovery()
        s = w.start(FULL)
        s.expect(s.end == JANUS and s.has(f'boot: trial janus {slot}') and whole(slot),
                 f'{what}: JanusOS {slot} not installed and started')
        w.flash.came_up(targets[slot])
        w.power_off()

    for slot in 'AB':
        install(slot, 'before')
        starts(slot, 'before')
    w.flash.set_recovery()
    base = Flash(w.flash.path + '.base', w.a.record)
    w.flash.copy_to(base.path)
    before = w.flash.chip()
    may = {code['A'] // BLOCK, SYS // BLOCK, w.a.record // BLOCK}
    for n in range(1, MOST_WRITES):
        ends = set()
        for arm, end in ((w.flash.cut_at, CUT), (w.flash.reset_at, RESET)):
            base.copy_to(w.flash.path)
            arm(n)
            s = w.start(FULL)
            ends.add(s.end)
            wrote = w.flash.wrote(before)
            s.expect(wrote <= may, f'write {n}: blocks {sorted(wrote)} written')
            if s.end != end:
                continue
            what = f'{end} {n}, ' + re.search(r'nand: (power cut .*)$', s.text, re.M)[1]
            kept = whole('B')
            print(f'{what}: JanusOS B {"starts" if kept else "has lost its /sys"}')
            w.power_off()
            if kept:
                starts('B', what)
            else:
                s = w.start()
                s.expect(s.up(), f'{what}: not in the menu')
            expect_backup(w, w.at)
            w.expect_fixed(what)
            install('A', what)
            starts('A', what)
        if ends == {JANUS}:
            break
    expect(n - 1 == INSTALL_WRITES, f'{n - 1} writes and erases, not {INSTALL_WRITES}')
    base.remove()


def only_backup_left(w, what):
    """A start past the limit with nothing to go back to: up in its menu, which offers no restore."""
    s = w.start(ONLY_READ)
    view = re.search(r'view \d+ screen \d+ battery \d+ flags 0x(\w+) ', s.text)
    s.expect(s.up() and s.has('the backup left as it is'), f'{what}: not up, or not left')
    s.expect(view and int(view[1], 16) & TAKEN_OVER and 'screen: restore_ask' not in s.text,
             f'{what}: a restore offered')
    return s


def case_main_lost(w):
    """The table at 0x0 does not read on a start: the slots are where the backup has them. Nothing of
    JBM's or JanusOS's goes in, JanusOS starts from its slot, a new JBM on trial leaves the table
    as it is; and with neither table nothing is started nor written, nor given up in the record. There
    is no way back while it does not read."""
    why = 'Its partition table is not one JBM knows.'
    s = w.start(FULL)
    s.expect(s.end == JANUS, 'JanusOS not installed and started')
    w.power_off()
    both = {'JanusOS A': JANUS_A, 'JanusOS B': JANUS_B}
    janus = w.flash.record(both)
    w.flash.set_recovery()
    receive(w, w.to)
    w.power_off()
    base = Flash(w.flash.path + '.base', w.a.record)
    w.flash.copy_to(base.path)
    main = w.flash.main()

    def lose(magic, backup):
        """The first page of 0x0 without its magic, or not reading by the ECC; and the backup too."""
        base.copy_to(w.flash.path)
        w.handed = None
        if magic:
            w.flash.write(0, b'\0' * 4 + main[4:])
        else:
            w.flash.tear(0)
        if backup:
            w.flash.tear(BLOCK)
        w.first = w.flash.first()

    for magic in (False, True):
        for backup in (False, True):
            what = f'0x0 {"of no magic" if magic else "torn"}' + (', the backup torn' if backup else '')
            lose(magic, backup)
            before = w.flash.chip()
            w.flash.set_recovery()
            s = w.start(NOTHING)
            s.expect(s.up() and s.has(f"why '{why}'") and
                     s.text.count('the package is refused') == 2, f'{what}: not refused')
            s.expect(s.has('no table reads, none of the slots') == backup,
                     f'{what}: the places of the slots')
            wrote = w.flash.wrote(before)
            # The trial that never came is given up, and slot B's JBM puts itself into slot A then
            mine = {w.a.record // BLOCK} | ({w.flash.jbm_slots['A'][0] // BLOCK} if w.to == 'A'
                                            else set())
            s.expect(wrote <= (set() if backup else mine), f'{what}: blocks {sorted(wrote)} written')
            s = w.start()
            if backup:
                s.expect(s.up() and w.flash.chip() == before, f'{what}: not in the menu, or written')
            else:
                s.expect(s.end == JANUS, f'{what}: JanusOS not started')
            expect(w.flash.record(both) == janus, f'{what}: JanusOS\'s record changed')
            # On trial: it comes up, and the backup is not switched
            lose(magic, backup)
            before = w.flash.chip()
            w.handed = w.to
            s = w.start()
            wrote = w.flash.wrote(before)
            s.expect(wrote <= (set() if backup else {w.a.record // BLOCK}),
                     f'{what}, on trial: blocks {sorted(wrote)} written')
            s.expect(s.slot == w.to and not s.has('jbm: stopped, '), f'{what}, on trial: an error')
            # Past the limit: the backup says the places, and is not enough to go back by
            lose(magic, backup)
            table = w.flash.backup()
            w.flash.set_count(START_LIMIT)
            s = w.start()
            s.expect(s.has('nothing written: the table at 0x0 does not read (') and
                     w.flash.backup() == table, f'{what}: a way back')
    base.remove()


# The cases of each of TAKES: how their names begin and end
TAKE_PARTS = [('wrong', case_take_wrong, '', {}), ('cut', case_take_cut, '', {'part': 'first'}),
              ('cut', case_take_cut, '_table', {'part': 'table'}),
              ('cut', case_take_cut, '_last', {'part': 'last'}),
              *(('again', case_take_again, f'_{i + 1}', {'third': i}) for i in range(3)),
              ('reset', case_take_reset, '', {}), ('bad', case_take_bad, '', {}),
              *(('hangs', case_take_hangs, f'_{i + 1}', {'half': i}) for i in range(2))]


COMMANDS = {'take': cmd_take, 'run': cmd_run, 'state': cmd_state,
            **{f'take_old_{s.lower()}': functools.partial(cmd_take_old, slot=s) for s in PART}}
CASES = {'self': case_self, 'self_back': case_self_back,
         'self_twin': case_self_twin,
         'self_cut_receive': case_self_cut_receive, 'self_cut_trial': case_self_cut_trial,
         'trial_hangs': case_trial_hangs, 'trial_unserving': case_trial_unserving,
         'hangs_later': case_hangs_later, 'unserving': case_unserving,
         'hangs_alone': case_hangs_alone, 'torn_update': case_torn_update,
         'back_cut': case_back_cut, 'torn_back': case_torn_back,
         'given_back': case_given_back, 'given_back_cut': case_given_back_cut,
         'torn_vendor': case_torn_vendor, 'torn_menu': case_torn_menu,
         'torn_pages': case_torn_pages, 'not_a_table': case_not_a_table,
         'no_page': case_no_page, 'not_back': case_not_back, 'no_table': case_no_table,
         'strange': case_strange, 'not_offered': case_not_offered, 'ram': case_ram,
         'off': case_off, 'charger': case_charger,
         **{f'{name}_{kind}': functools.partial(case, kind=kind)
            for name, case in STAY_CASES.items() for kind in STAYERS},
         'stay_not': case_stay_not,
         'early_fault': case_early_fault, 'early_spin': case_early_spin}
for _name, (_tables, _jbm) in TAKES.items():
    CASES |= {f'take_{_part}_{_name}{_n}': functools.partial(_case, tables=_tables, jbm=_jbm, **_how)
              for _part, _case, _n, _how in TAKE_PARTS}
CASES |= {'table_lost_a': functools.partial(case_table_lost, slot='A'),
          'table_lost_b': functools.partial(case_table_lost, slot='B'),
          'mend': case_mend, 'mend_torn': case_mend_torn, 'mend_hangs': case_mend_hangs,
          'old_unknown': case_old_unknown, 'old_kept': case_old_kept, 'janus_cut': case_janus_cut,
          'main_lost': case_main_lost, 'self_wrong': case_self_wrong,
          'given_back_wrong': case_given_back_wrong,
          **{f'given_back_wrong_menu_{s.lower()}':
             functools.partial(back_wrong, jbm=s, chip='known', early=False) for s in PART}}
NEED_STALLED = ('trial_hangs', 'hangs_later', 'hangs_alone', 'mend_hangs', 'old_unknown',
                *(name for name in CASES if name.startswith('take_hangs_')))
NEED_EARLY = {'early_fault': '--early-fault', 'early_spin': '--early-spin'}
NEED_UNSERVING = tuple(name for name in CASES if name.endswith('unserving'))


def program(s):
    slot, _, path = s.partition('=')
    if slot not in PART or not os.path.isfile(path):
        raise argparse.ArgumentTypeError(f'{s}: expected A=ELF or B=ELF, ELF a file')
    return slot, os.path.abspath(path)


def slots(s):
    a, b, size = (int(v, 0) for v in s.split(','))
    return {'A': (a, size), 'B': (b, size)}


def parse():
    p = argparse.ArgumentParser(allow_abbrev=False,
                                usage='boot_chain.py OPTIONS COMMAND, see the top of the file')
    p.add_argument('--bridge', type=os.path.abspath)
    p.add_argument('--program', dest='programs', type=program, action='append', default=[])
    p.add_argument('--stalled', type=os.path.abspath)
    p.add_argument('--early-fault', type=os.path.abspath)
    p.add_argument('--early-spin', type=os.path.abspath)
    p.add_argument('--unserving', type=os.path.abspath)
    p.add_argument('--flash', type=os.path.abspath, required=True)
    p.add_argument('--from', dest='start_from', type=os.path.abspath)
    p.add_argument('--out', type=os.path.abspath)
    p.add_argument('--tables', type=os.path.abspath)
    p.add_argument('--record', type=lambda s: int(s, 0), default=0xe40000)
    p.add_argument('--jbm-slots', type=slots, default=Flash.jbm_slots, metavar='OFF_A,OFF_B,SIZE')
    p.add_argument('command', choices=(*COMMANDS, *CASES))
    p.add_argument('words', nargs='*')
    a = p.parse_args()
    a.programs = dict(a.programs)
    Flash.jbm_slots = a.jbm_slots
    if a.command != 'state':
        if not a.bridge or 'A' not in a.programs:
            p.error(f'{a.command} needs --bridge and --program A=ELF')
        a.programs.setdefault('B', a.programs['A'])
    if (a.command in CASES or a.command.startswith('take_old_')) and not a.start_from:
        p.error(f'{a.command} needs --from, a watch taken over')
    if a.command in NEED_STALLED and not a.stalled:
        p.error(f'{a.command} needs --stalled')
    if a.command in NEED_EARLY and not getattr(a, a.command):
        p.error(f'{a.command} needs {NEED_EARLY[a.command]}')
    if a.command in NEED_UNSERVING and not a.unserving:
        p.error(f'{a.command} needs --unserving')
    if len(a.words) > (2 if a.command == 'run' else 0):
        p.error(f'{a.command}: too many words')
    if a.words and not os.path.isfile(a.words[0]):
        p.error(f'{a.words[0]}: no such script')
    a.out = a.out or a.flash + '.logs'
    return a


def main():
    a = parse()
    os.makedirs(os.path.dirname(a.flash), exist_ok=True)
    os.makedirs(a.out, exist_ok=True)
    if a.command not in ('run', 'state'):
        # The logs are of one run of a test; run's go on from the last one's
        for name in filter(LOG_NAME.match, os.listdir(a.out)):
            os.remove(os.path.join(a.out, name))
    w = Watch(a)
    try:
        # But one to be made of a watch of the other places
        if a.start_from and not a.command.startswith('take_old_'):
            w.fresh()
        {**COMMANDS, **CASES}[a.command](w)
    except Fail as e:
        print(f'boot_chain: {a.command} FAILED: {e}')
        return 1
    except subprocess.TimeoutExpired as e:
        print(f'boot_chain: {a.command} FAILED: start {w.n} did not end in {e.timeout:.0f} s')
        return 1
    print(f'boot_chain: {a.command} passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
