// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the page lets the user do (src/rules.js), for each kind of watch it may be connected to,
 * and what a package is (src/kind.js), from the names its program carries.
 */
import assert from 'node:assert/strict';
import test from 'node:test';

import { packageKind } from '../src/kind.js';
import { IMG, PACKET_DATA, PACKET_HEAD, put32 } from '../src/protocol.js';
import { ANSWER, SCREEN } from '../src/remote.js';
import { PAGES, actionWhy, backToMenu, behind, next, pageListed, pageWhy } from '../src/rules.js';

// An image's body as a package has it: packets of a hash, an offset and the bytes
function body(data) {
  const n = Math.ceil(data.length / PACKET_DATA);
  const b = new Uint8Array(data.length + n * PACKET_HEAD);
  for (let k = 0, o = 0; k < n; k++) {
    const piece = data.subarray(k * PACKET_DATA, (k + 1) * PACKET_DATA);
    put32(b, o + 32, k * PACKET_DATA);
    b.set(piece, o + PACKET_HEAD);
    o += PACKET_HEAD + piece.length;
  }
  return b;
}

// A program of n bytes with "text\0" somewhere past its first packet
function program(text, n = 5000) {
  const d = new Uint8Array(n).fill(0x55);
  const t = new TextEncoder().encode(`${text}\0`);
  d.set(t, 3000);
  return d;
}

const pkg = (...images) => ({ ctrl: new Uint8Array(0), images: images.map(([id, d]) => ({ id, body: body(d) })) });

test('a package told by its images and the program it carries', () => {
  const jbm = program('Janus Boot Manager 0.2-t35');
  const janus = program('JanusOS 0.2-t36');
  const sys = new Uint8Array(100).fill(1);
  assert.deepEqual(packageKind(pkg([IMG.HCPU, jbm])), { kind: 'stock', program: 'jbm', version: '0.2-t35', model: null });
  assert.deepEqual(packageKind(pkg([IMG.JBM, jbm])), { kind: 'jbm', program: 'jbm', version: '0.2-t35', model: null });
  // JBM's own update carrying another program, or none of ours, is not one
  assert.equal(packageKind(pkg([IMG.JBM, janus])).kind, null);
  assert.equal(packageKind(pkg([IMG.JBM, program('Something 1.0')])).kind, null);
  assert.deepEqual(packageKind(pkg([IMG.HCPU, janus], [IMG.SYS_SPARSE, sys])), { kind: 'janus', program: 'janus', version: '0.2-t36', model: null });
  assert.deepEqual(packageKind(pkg([IMG.HCPU, janus], [IMG.RES, sys])), { kind: 'janus', program: 'janus', version: '0.2-t36', model: null });
  assert.deepEqual(packageKind(pkg([IMG.HCPU, janus])), { kind: 'code', program: 'janus', version: '0.2-t36', model: null });
  assert.deepEqual(packageKind(pkg([IMG.RAM, janus])), { kind: 'ram', program: 'janus', version: '0.2-t36', model: null });
  // The format string is no version; a program with neither name is none of ours
  assert.equal(packageKind(pkg([IMG.HCPU, program('Janus Boot Manager %s')])).kind, null);
  assert.equal(packageKind(pkg([IMG.HCPU, program('Something 1.0')])).kind, null);
  // JBM with /sys is nothing the page sends
  assert.equal(packageKind(pkg([IMG.HCPU, jbm], [IMG.SYS_SPARSE, sys])).kind, null);
  // A name across two packets is found too
  const across = new Uint8Array(PACKET_DATA * 2).fill(0x55);
  across.set(new TextEncoder().encode('JanusOS 0.3\0'), PACKET_DATA - 4);
  assert.equal(packageKind(pkg([IMG.HCPU, across])).version, '0.3');
});

const view = (o = {}) => ({ seq: 1, screen: SCREEN.MENU, battery: 80, charging: true, canBoot: false, canInstall: true,
  installed: false, checking: false, backupOnly: false, noBackup: false, takenOver: false, percent: 0, done: 0, total: 0, why: '', ...o });

const STATES = {
  off: { conn: 'off' },
  stock: { conn: 'on', program: 'stock', bad: [] },
  first: { conn: 'on', program: 'jbm', bad: [], takenOver: false, view: view(), shell: false },
  installed: { conn: 'on', program: 'jbm', bad: [], takenOver: true, view: view({ canBoot: true, installed: true }), shell: false },
  checking: { conn: 'on', program: 'jbm', bad: [], takenOver: true, view: view({ installed: true, checking: true, total: 1 }), shell: false },
  failed: { conn: 'on', program: 'jbm', bad: [], takenOver: true, view: view({ installed: true, why: 'JanusOS A failed its trials, given up' }), shell: false },
  unknown: { conn: 'on', program: 'jbm', bad: [], takenOver: false, view: view({ canInstall: false, backupOnly: true }), shell: false },
  dark: { conn: 'on', program: 'jbm', bad: [], takenOver: false, view: view({ canInstall: false, backupOnly: true, noBackup: true }), shell: false },
  waiting: { conn: 'on', program: 'jbm', bad: [], takenOver: true, view: view({ screen: SCREEN.WAITING }), shell: false },
  error: { conn: 'on', program: 'jbm', bad: [], takenOver: true, view: view({ screen: SCREEN.ERROR, why: 'Taking the watch over failed (-5)' }), shell: false },
  janus: { conn: 'on', program: 'janus', bad: [], shell: false },
  janusDev: { conn: 'on', program: 'janus', bad: [], shell: true },
  wrong: { conn: 'on', program: 'jbm', bad: ['NAND ID 01 02 03'], takenOver: false, view: view(), shell: false },
};

const open = (s) => PAGES.map((p) => p.key).filter((k) => !pageWhy(k, STATES[s]));

test('the pages each program has', () => {
  assert.deepEqual(open('off'), ['overview']);
  assert.deepEqual(open('stock'), ['overview', 'install']);
  assert.deepEqual(open('first'), ['overview', 'janus', 'jbm', 'screen', 'backup', 'log']);
  assert.deepEqual(open('janus'), ['overview', 'janus', 'jbm', 'log']);
  assert.deepEqual(open('janusDev'), ['overview', 'janus', 'jbm', 'log', 'shell']);
  assert.match(pageWhy('install', STATES.installed), /Done/);
  assert.match(pageWhy('backup', STATES.janus), /restart into it/);
  assert.match(pageWhy('shell', STATES.first), /release build/);
  // Not yet asked: neither open nor said to be missing
  assert.match(pageWhy('shell', { ...STATES.first, shell: undefined }), /Asking/);
});

test('the power diary: listed only where a JanusOS keeps one, or once one was read', () => {
  const listed = (f) => PAGES.filter((p) => pageListed(p.key, f)).map((p) => p.key).includes('usage');
  for (const s of Object.values(STATES)) {
    assert.equal(listed(s), false);
    // The other pages always are
    assert.equal(PAGES.filter((p) => pageListed(p.key, s)).length, PAGES.length - 1);
  }
  const has = { ...STATES.janusDev, usage: { session: 1 } };
  assert.ok(listed(has));
  assert.equal(pageWhy('usage', has), null);
  assert.equal(actionWhy('readUsage', has), '');
  assert.match(actionWhy('readUsage', { ...has, task: 'Restarting JanusOS' }), /Wait for/);
  // The watch gone, or another program there: the diary read stays, and is not read again
  const gone = { ...STATES.off, diary: { hours: [] } };
  assert.ok(listed(gone));
  assert.equal(pageWhy('usage', gone), null);
  assert.equal(actionWhy('readUsage', gone), 'Connect first');
  assert.match(actionWhy('readUsage', { ...STATES.installed, diary: { hours: [] } }), /keeps no power diary/);
  // Gone while the first one is read: not turned away before what had come is there
  assert.ok(listed({ ...STATES.off, reading: true }));
  assert.equal(pageWhy('usage', { ...STATES.off, reading: true }), null);
});

const WHOSE = 'This package is for another watch, the HK10 Pro Max+';
const can = (a, s, kind) => actionWhy(a, STATES[s], kind) === '';

test('each action only where it goes, with the package it takes', () => {
  // The watch's own firmware: JBM for it, nothing else
  assert.ok(can('sendStock', 'stock', 'stock'));
  assert.match(actionWhy('sendStock', STATES.stock, 'code'), /does not go here/);
  assert.match(actionWhy('sendStock', STATES.stock), /Pick a package/);
  assert.match(actionWhy('sendStock', STATES.first, 'stock'), /Only the stock firmware/);
  // JBM, not yet taken over: install, back up, restore; not its own update
  assert.ok(can('installJanus', 'first', 'janus'));
  assert.ok(can('backup', 'first'));
  assert.ok(can('restore', 'first'));
  assert.match(actionWhy('selfUpdate', STATES.first, 'jbm'), /taken over/);
  assert.match(actionWhy('start', STATES.first), /None installed/);
  // Taken over, JanusOS in: start it, install again, its own update; no restore
  assert.ok(can('start', 'installed'));
  assert.ok(can('installJanus', 'installed', 'janus'));
  assert.ok(can('selfUpdate', 'installed', 'jbm'));
  assert.match(actionWhy('restore', STATES.installed), /taken over/);
  // No ftab yet, the view saying it all the same
  assert.match(actionWhy('restore', { ...STATES.first, takenOver: undefined, view: view({ takenOver: true }) }), /taken over/);
  // A program into RAM, only from a JBM that says it takes one
  assert.equal(actionWhy('ram', { ...STATES.installed, ramLoad: true }, 'ram'), '');
  assert.match(actionWhy('ram', STATES.installed, 'ram'), /Not in this build/);
  // The other watch's package: not sent, wherever it would go. What it is comes first
  for (const [a, state, kind] of [['installJanus', 'installed', 'janus'], ['selfUpdate', 'installed', 'jbm'],
    ['sendStock', 'stock', 'stock'], ['janusUpdate', 'janus', 'janus']]) {
    assert.equal(actionWhy(a, STATES[state], kind, WHOSE), WHOSE);
  }
  assert.equal(actionWhy('ram', { ...STATES.installed, ramLoad: true }, 'ram', WHOSE), WHOSE);
  assert.match(actionWhy('installJanus', STATES.installed, 'jbm', WHOSE), /does not go here/);
  // Its program alone, over the /sys there; not before one is
  assert.ok(can('installJanus', 'installed', 'code'));
  assert.match(actionWhy('installJanus', STATES.first, 'code'), /needs a \/sys installed/);
  assert.match(actionWhy('installJanus', STATES.installed, 'stock'), /does not go here/);
  // JanusOS still read back: started a little later, all else at once
  assert.match(actionWhy('start', STATES.checking), /is checking JanusOS/);
  assert.ok(can('installJanus', 'checking', 'janus'));
  assert.ok(can('selfUpdate', 'checking', 'jbm'));
  assert.equal(actionWhy('ram', { ...STATES.checking, ramLoad: true }, 'ram'), '');
  // JanusOS that failed: not started, installed again
  assert.match(actionWhy('start', STATES.failed), /failed its trials/);
  assert.ok(can('installJanus', 'failed', 'janus'));
  // A flash JBM does not know: a backup only, as the watch's menu has it
  assert.match(actionWhy('installJanus', STATES.unknown, 'janus'), /does not know this flash/);
  assert.match(actionWhy('selfUpdate', STATES.unknown, 'jbm'), /does not know this flash/);
  assert.ok(can('backup', 'unknown'));
  assert.match(actionWhy('restore', STATES.unknown), /does not know this flash/);
  assert.match(actionWhy('backup', STATES.dark), /cannot be read/);
  // A watch JBM does not know: neither program installed, all it does on any other watch
  const stranger = { ...STATES.first, model: 'unknown', ramLoad: true, view: view({ canInstall: false }) };
  assert.match(actionWhy('installJanus', stranger, 'janus'), /does not know the watch/);
  assert.match(actionWhy('selfUpdate', stranger, 'jbm'), /does not know the watch/);
  for (const [a, kind] of [['backup'], ['restore'], ['ram', 'ram']]) assert.equal(actionWhy(a, stranger, kind), '', a);
  // Waiting for JanusOS, as after a takeover cut short: sent at once; what needs the menu waits
  assert.ok(can('installJanus', 'waiting', 'janus'));
  assert.match(actionWhy('backup', STATES.waiting), /Waiting for JanusOS.*menu/);
  // JanusOS: its update through JBM, its restarts; none of it from JBM
  assert.ok(can('janusUpdate', 'janus', 'janus'));
  assert.ok(can('janusUpdate', 'janus', 'code'));
  assert.match(actionWhy('janusUpdate', STATES.janus, 'jbm'), /does not go here/);
  assert.match(actionWhy('janusUpdate', STATES.installed, 'janus'), /From JanusOS/);
  assert.ok(can('toJbm', 'janus'));
  assert.match(actionWhy('start', STATES.janus), /Only JBM/);
  // Another watch than the one picked: nothing written to it, reading is fine
  assert.match(actionWhy('installJanus', STATES.wrong, 'janus'), /Not the watch picked/);
  assert.match(actionWhy('restore', STATES.wrong), /Not the watch picked/);
  assert.match(actionWhy('janusUpdate', { ...STATES.janus, bad: ['x'] }, 'janus'), /Not the watch picked/);
  assert.ok(can('backup', 'wrong'));
  // JBM's screen not come yet: nothing of it
  const starting = { ...STATES.first, view: undefined };
  for (const a of ['installJanus', 'backup', 'start', 'restore']) assert.match(actionWhy(a, starting, 'janus'), /starting/);
  // A screen not the menu: back to it first
  const backing = { ...STATES.first, view: view({ screen: SCREEN.BACKING_UP }) };
  assert.match(actionWhy('backup', backing), /back to its menu/);
  assert.match(actionWhy('restore', backing), /back to its menu/);
  // The error screens: restarted from, as their own button; nothing else
  assert.ok(can('reboot', 'error'));
  assert.ok(can('reboot', 'installed'));
  assert.match(actionWhy('reboot', STATES.waiting), /back to its menu/);
  assert.match(actionWhy('installJanus', STATES.error, 'janus'), /"Something went wrong"/);
  // One task at a time
  assert.match(actionWhy('backup', { ...STATES.first, task: 'Backing up sys' }), /Wait for "Backing up sys"/);
});

test('a partition table there cannot be: nothing written, whatever else is right; read from, and started, it is', () => {
  const strange = (s, more) => ({ ...STATES[s], takenOver: false, strange: true, ...more });
  for (const [a, s, kind] of [['installJanus', 'installed', 'janus'], ['installJanus', 'installed', 'code'], ['installJanus', 'waiting', 'janus'],
    ['selfUpdate', 'installed', 'jbm'], ['janusUpdate', 'janus', 'janus'], ['restore', 'first']]) {
    assert.equal(actionWhy(a, { ...STATES[s] }, kind), '', a);
    assert.match(actionWhy(a, strange(s), kind), /partition table is neither .*: nothing is written to it/, a);
  }
  for (const a of ['backup', 'start', 'reboot']) assert.equal(actionWhy(a, strange('installed')), '', a);
  assert.equal(actionWhy('ram', strange('installed', { ramLoad: true }), 'ram'), '');
  assert.deepEqual(next(strange('installed')).acts.map(([a]) => a), ['go:backup']);
  assert.deepEqual(next(strange('janus')).acts.map(([a]) => a), ['toJbm']);
  assert.match(next(strange('first')).text, /nothing is written to it/);
});

test('a JBM from before the session: updated first, where it can be', () => {
  const old = (s, more) => ({ ...STATES[s], sealed: false, ...more });
  for (const s of ['installed', 'checking', 'failed', 'waiting', 'error']) assert.ok(behind(old(s)), s);
  // Its table not there yet, by its own word; a new one; not taken over, when it takes no update; JanusOS
  assert.ok(behind(old('first', { takenOver: undefined, view: view({ takenOver: true }) })));
  for (const f of [{ ...STATES.installed, sealed: true }, STATES.installed, old('first'), old('janus'), old('stock')]) assert.equal(behind(f), false);
  for (const s of ['installed', 'checking', 'failed']) {
    assert.equal(next(old(s)).title, 'Update JBM first');
    assert.deepEqual(next(old(s)).acts.map(([a]) => a), ['go:jbm', 'go:janus']);
    assert.equal(actionWhy('selfUpdate', old(s), 'jbm'), '');
    // For those who mean it
    assert.equal(actionWhy('installJanus', old(s), 'janus'), '');
  }
  assert.equal(next(old('error')).acts[0][0], 'reboot');
  assert.equal(next(old('first')).title, 'Install JanusOS');
});

test('what to do next', () => {
  assert.equal(next(STATES.off).acts[0][0], 'connect');
  assert.match(next({ ...STATES.off, stockName: 'HK10 ULTRA3' }).text, /stock firmware shows as "HK10 ULTRA3"/);
  assert.match(next(STATES.off).text, /stock firmware shows as the watch's own name/);
  assert.equal(next(STATES.stock).acts[0][0], 'go:install');
  assert.equal(next(STATES.first).acts[0][0], 'go:janus');
  assert.match(next(STATES.first).text, /Nothing has been written yet/);
  const taken = next({ ...STATES.first, takenOver: true });
  assert.match(taken.text, /taken over, but JanusOS is not on it yet/);
  assert.equal(taken.acts[0][0], 'go:janus');
  assert.match(next({ ...STATES.first, view: view({ takenOver: true }) }).text, /taken over/);
  assert.equal(next(STATES.installed).acts[0][0], 'start');
  assert.match(next(STATES.checking).title, /is checking JanusOS/);
  assert.match(next(STATES.failed).text, /failed its trials/);
  assert.equal(next(STATES.unknown).acts[0][0], 'go:backup');
  // A model it does not know, its flash read all the same: not "Install JanusOS"
  const other = next({ ...STATES.first, view: view({ canInstall: false, why: 'The firmware names another watch.' }) });
  assert.equal(other.acts[0][0], 'go:backup');
  assert.match(other.text, /^The firmware names another watch\. /);
  assert.equal(next(STATES.waiting).acts[0][0], 'go:janus');
  assert.deepEqual(next(STATES.waiting).acts.map(([a]) => a), ['go:janus', 'toMenu']);
  assert.equal(next(STATES.wrong).acts.length, 0);
  // JanusOS: updated through JBM
  assert.deepEqual(next(STATES.janus).acts.map(([a]) => a), ['go:janus', 'toJbm']);
  // The error screen: why, and Restart
  const err = next(STATES.error);
  assert.equal(err.title, 'Something went wrong');
  assert.match(err.text, /^Taking the watch over failed \(-5\)\. Restart the watch/);
  assert.deepEqual(err.acts.map(([a]) => a), ['reboot', 'go:screen']);
  assert.equal(next({ ...STATES.first, view: view({ screen: SCREEN.RESTORE_FAILED }) }).acts[0][0], 'reboot');
  // Another screen: shown on the Watch screen page
  assert.equal(next({ ...STATES.first, view: view({ screen: SCREEN.RECEIVING }) }).acts[0][0], 'go:screen');
});

test('a task that failed, said first with why; one stopped, not', () => {
  const ended = { name: 'Installing JanusOS', failed: true, why: 'Put the watch on its charger first.', percent: 0 };
  const n = next({ ...STATES.first, ended });
  assert.equal(n.title, 'Installing JanusOS: failed');
  assert.match(n.text, /^Put the watch on its charger first\. Nothing has been written yet/);
  assert.equal(n.acts[0][0], 'go:janus');
  // Its why without a full stop gets one; the link lost, said while not connected too
  const lost = next({ conn: 'off', ended: { ...ended, why: 'The web page went: JanusOS did not all come in' } });
  assert.equal(lost.title, 'Installing JanusOS: failed');
  assert.match(lost.text, /^The web page went: JanusOS did not all come in\. Have the watch near/);
  assert.equal(lost.acts[0][0], 'connect');
  // Stopped from the page: what comes next only
  assert.equal(next({ ...STATES.first, ended: { ...ended, failed: false } }).title, 'Install JanusOS');
});

test('the page sends the watch back to its menu from any screen but the restore under way', () => {
  for (const screen of [SCREEN.BACKING_UP, SCREEN.WAITING, SCREEN.PREPARING, SCREEN.RECEIVING,
    SCREEN.RECEIVING_SELF, SCREEN.ERASING, SCREEN.ERROR, SCREEN.RESTORE_ASK, SCREEN.RESTORE_FAILED]) {
    assert.equal(backToMenu(view({ screen })), ANSWER.TO_MENU);
    assert.equal(actionWhy('toMenu', { ...STATES.first, view: view({ screen }) }), '');
  }
  assert.equal(backToMenu(view()), null);
  assert.match(actionWhy('toMenu', STATES.first), /at its menu/);
  assert.equal(backToMenu(view({ screen: SCREEN.RESTORING })), null);
  assert.match(actionWhy('toMenu', { ...STATES.first, view: view({ screen: SCREEN.RESTORING }) }), /Nothing stops the restore/);
  assert.equal(backToMenu(undefined), null);
  assert.match(actionWhy('toMenu', STATES.janus), /Only JBM/);
  // Not while a task runs: its own Stop does it
  assert.match(actionWhy('toMenu', { ...STATES.waiting, task: 'Installing JanusOS' }), /Wait for/);
});
