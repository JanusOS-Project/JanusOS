// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's screen on the page: the view as it comes, the screen and the buttons it has,
 * and views pushed while a backup has the link.
 */
import assert from 'node:assert/strict';
import test from 'node:test';

import { BackupReceiver } from '../src/backup.js';
import { MSG, fragments } from '../src/protocol.js';
import { ANSWER, Remote, SCREEN, batteryStatus, buttons, draw, parseView } from '../src/remote.js';
import { atBoth } from './both.mjs';
import { ModelLink, NAND, VIEW, viewMessage } from './model.mjs';

test('the view, and none yet', () => {
  const v = parseView(viewMessage().subarray(4));
  const other = viewMessage().subarray(4).slice();
  other[2] = 3;
  assert.equal(parseView(other), null);
  assert.deepEqual(v, { seq: 7, screen: SCREEN.MENU, battery: 80, charging: false, canBoot: true,
    canInstall: true, installed: true, checking: false, backupWait: false, backupOnly: false, noBackup: false, takenOver: false, percent: 0,
    done: 0, total: 0, why: 'asked' });
  // Erasing: the blocks erased of all
  const e = parseView(viewMessage({ ...VIEW, screen: SCREEN.ERASING, done: 37, total: 1210 }).subarray(4));
  assert.deepEqual([e.done, e.total], [37, 1210]);
  assert.equal(e.checking, false);
  // The menu, JanusOS still read back: 0 of 1
  const c = parseView(viewMessage({ ...VIEW, done: 0, total: 1 }).subarray(4));
  assert.deepEqual([c.screen, c.checking], [SCREEN.MENU, true]);
  // Version 1: the seconds of a wait in their place, not taken for blocks
  assert.deepEqual(parseView(viewMessage({ ...VIEW, leftS: 300 }, 1).subarray(4)), v);
  assert.equal(parseView(viewMessage(null).subarray(4)), null);
  assert.equal(parseView(viewMessage({ ...VIEW, battery: 0xff }).subarray(4)).battery, null);
  assert.equal(parseView(viewMessage({ ...VIEW, flags: 0x10 }).subarray(4)).backupOnly, true);
  assert.equal(parseView(viewMessage({ ...VIEW, flags: 0x30 }).subarray(4)).noBackup, true);
  assert.equal(parseView(viewMessage({ ...VIEW, flags: 0x4e }).subarray(4)).takenOver, true);
});

test('the buttons, as the watch has them', () => {
  const menu = (o) => buttons({ screen: SCREEN.MENU, canBoot: false, canInstall: false, installed: false, ...o })
    .map(([l]) => l);
  // Installing and backing up are the page's: never in the watch's menu
  assert.deepEqual(menu({}), ['Restore vendor firmware', 'Restart', 'Power off']);
  assert.deepEqual(menu({ canBoot: true, canInstall: true, installed: true }),
    ['Start JanusOS', 'Restore vendor firmware', 'Restart', 'Power off']);
  // Still read back: in its place from the first, with no answer until it can be started
  assert.deepEqual(menu({ checking: true, canInstall: true, installed: true, takenOver: true }),
    ['Checking JanusOS...', 'Restart', 'Power off']);
  assert.equal(buttons({ screen: SCREEN.MENU, checking: true })[0][1], null);
  // Taken over, the watch's own firmware gone: no restore of it
  assert.deepEqual(menu({ canBoot: true, canInstall: true, installed: true, takenOver: true }),
    ['Start JanusOS', 'Restart', 'Power off']);
  // A flash JBM can only back up, or not even read: no restore either
  assert.deepEqual(menu({ backupOnly: true }), ['Restart', 'Power off']);
  assert.deepEqual(menu({ backupOnly: true, noBackup: true }), ['Restart', 'Power off']);
  assert.deepEqual(buttons({ screen: SCREEN.RESTORE_ASK }),
    [['Cancel', ANSWER.CANCEL], ['Restore', ANSWER.RESTORE]]);
  // What the page asked for has no button on the watch: only the page ends it
  for (const screen of [SCREEN.BACKING_UP, SCREEN.WAITING, SCREEN.RECEIVING, SCREEN.RECEIVING_SELF, SCREEN.ERASING])
    assert.deepEqual(buttons({ screen }), []);
  // The error screens, the restore's failing too: Restart, and nothing counting down to it
  assert.deepEqual(buttons({ screen: SCREEN.ERROR }), [['Restart', ANSWER.REBOOT]]);
  assert.deepEqual(buttons({ screen: SCREEN.RESTORE_FAILED }), [['Restart', ANSWER.REBOOT]]);
});

test('the screen drawn as the watch draws it', () => {
  const v = (o) => ({ ...parseView(viewMessage().subarray(4)), why: '', ...o });
  // Erasing: blocks, and its bar by them
  assert.deepEqual(draw(v({ screen: SCREEN.ERASING, done: 30, total: 120 })), { title: 'Erasing',
    value: '30 of 120 blocks', busy: false, body: 'Making room for the update.', warn: 'Do not turn the watch off.', bar: 25 });
  // Coming in: the watch's percent, its bar; over a JanusOS installed, an update
  assert.deepEqual(draw(v({ screen: SCREEN.RECEIVING, percent: 42 })), { title: 'Updating JanusOS',
    value: '42%', busy: false, body: 'Keep the web page open on your phone.', warn: 'Do not turn the watch off.', bar: 42 });
  assert.equal(draw(v({ screen: SCREEN.RECEIVING, installed: false })).title, 'Installing JanusOS');
  const wait = parseView(viewMessage({ ...VIEW, flags: 0x80, screen: SCREEN.BACKING_UP }).subarray(4));
  assert.equal(draw(wait).bar, null);
  assert.equal(draw(wait).title, 'Back up the flash');
  assert.equal(draw(v({ screen: SCREEN.BACKING_UP, percent: 0 })).value, '0%');
  assert.equal(draw(v({ screen: SCREEN.CHECKING })).busy, true);
  assert.equal(draw(v({ screen: SCREEN.RESTORE_ASK })).warn, 'JanusOS will be removed.');
  // What went wrong, and no bar
  assert.deepEqual(draw(v({ screen: SCREEN.ERROR, why: 'Taking the watch over failed (-5)' })),
    { title: 'Something went wrong', body: 'Taking the watch over failed (-5)', warn: '', bar: null, value: '', busy: false });
  assert.equal(draw(v({ screen: SCREEN.RESTORE_FAILED, why: 'x' })).body, 'x');
  // Waiting, why it waits again
  assert.equal(draw(v({ screen: SCREEN.WAITING, why: 'The package is not JanusOS.' })).body,
    'The package is not JanusOS. Send JanusOS from the web page on your phone.');
  // The menu: its why
  assert.equal(draw(v({ why: 'Put the watch on its charger first.' })).body, 'Put the watch on its charger first.');
});

atBoth('answers taken and refused', async (link, come) => {
  const l = new ModelLink(244);
  const views = [];
  const r = new Remote(await link(l), (v) => views.push(v));
  await r.start();
  await come();
  assert.equal(views.length, 1);
  await r.answer(ANSWER.BACKUP);
  await assert.rejects(() => r.answer(99), /code 2/);
  // For a screen the watch has left; the menu, though, on any, as JBM takes it
  await assert.rejects(() => r.answer(ANSWER.INSTALL, SCREEN.WAITING), /code 12/);
  await r.answer(ANSWER.TO_MENU, SCREEN.WAITING);
});

atBoth('an answer the link cannot send, and answers the watch never gets to', async (link, come) => {
  const l = new ModelLink(244);
  const r = new Remote(await link(l), () => {}, { timeoutMs: 50 });
  await r.start();
  await come();
  const write = l.write.bind(l);
  l.write = async () => { throw new Error('link down'); };
  await assert.rejects(() => r.answer(ANSWER.BACKUP), /link down/);
  assert.equal(r.pending.length, 0);
  // Sent, and the link goes before the answer comes
  l.write = async () => {};
  const p = r.answer(ANSWER.BACKUP);
  await new Promise((res) => setTimeout(res, 5));
  r.gone();
  await assert.rejects(() => p, /the watch went/);
  l.write = write;
  await r.answer(ANSWER.BACKUP);
});

atBoth('a view pushed in the middle of a backup goes to the screen, not the backup', async (link) => {
  const l = new ModelLink(244), on = await link(l);
  const views = [];
  const r = new Remote(on, (v) => views.push(v));
  await r.start();
  const b = new BackupReceiver(on);
  // JBM's screen changes as the backup starts: pushed before the first page
  const read = l._read.bind(l);
  l._read = (first, count) => [{ exact: true, msg: viewMessage({ ...VIEW, seq: 8, screen: SCREEN.BACKING_UP }) },
    ...read(first, count)];
  await b.run();
  assert.equal(b.next_, NAND.pagesPerBlock * NAND.blocks);
  assert.ok(views.length >= 2);
  assert.equal(views.at(-1).screen, SCREEN.BACKING_UP);
  r.stop();
  assert.equal(on.listeners[MSG.VIEW], undefined);
});

test('messages of two senders on one link do not mix', async () => {
  const writes = [];
  const link = { mtu: 20, write: async (f) => { await new Promise((res) => setTimeout(res, 1)); writes.push(f); } };
  const { sendMessage } = await import('../src/protocol.js');
  await Promise.all([sendMessage(link, 1, new Uint8Array(60)), sendMessage(link, 2, new Uint8Array(1))]);
  const first = fragments(new Uint8Array(64), 20).length;
  // The long message's fragments all come before the short one
  assert.equal(writes.length, first + 1);
  assert.equal(writes.at(-1)[1], 0);
  assert.ok(writes.slice(0, first).every((f) => f[1] !== 0));
});

test('battery label and indicator follow the watch, including zero and unknown', () => {
  assert.deepEqual(batteryStatus(null), { text: '', power: '' });
  assert.deepEqual(batteryStatus({ battery: null, charging: true }), { text: 'Battery unknown', power: '' });
  assert.deepEqual(batteryStatus({ battery: 0, charging: false }), { text: '0%', power: 'battery' });
  assert.deepEqual(batteryStatus({ battery: 77, charging: true }), { text: '77% Charging', power: 'charging' });
});
