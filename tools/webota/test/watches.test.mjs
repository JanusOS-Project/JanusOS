// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The table of watches, and what the page says when the watch is not the one picked: by its
 * Bluetooth name and JBM's take on the model, nothing else; the model the page does
 * not know, nothing checked; the partitions, from what JBM read of the watch's own
 * firmware's partition table and the watch's own ftab; and the picked one in the backup file's
 * head.
 */
import assert from 'node:assert/strict';
import test from 'node:test';

import { BackupReceiver, parseBackup } from '../src/backup.js';
import { put32 } from '../src/protocol.js';
import { OLD_PLACES, TAKEN_OVER, WATCHES, askDevice, checkWatch, packageFor, parseFtab, partsOf, strangeTable, takenOver, watchByKey, watchByName } from '../src/watches.js';
import { atBoth } from './both.mjs';
import { DEVICE, ModelLink, NAND, deviceInfoMessage, nandPage } from './model.mjs';

const proMax = watchByKey('hk10promax');
const proMaxPlus = watchByKey('hk10promaxplus');
const unsupported = watchByKey('unsupported');

// The real one of a Pro Max: what matters of it
function proMaxDump() {
  const b = new Uint8Array(2048);
  put32(b, 0, 0x53454346);
  const rows = [[0, 0x62000000, 0x20000], [1, 0x12005000, 0x2000], [3, 0x62060000, 0x10000],
    [4, 0x622c0000, 0x389000], [5, 0x12000000, 0x10000], [7, 0x62060000, 0x10000],
    [8, 0x62660000, 0x389000], [9, 0x20010000, 0x10000]];
  for (const [i, base, size] of rows) { put32(b, 4 + 16 * i, base); put32(b, 8 + 16 * i, size); }
  return b;
}

// The same once taken over, as its backup has it: JBM's slots
function takenDump() {
  const b = proMaxDump();
  for (const [i, base] of [[4, 0x622c0000], [8, 0x624c0000]]) { put32(b, 4 + 16 * i, base); put32(b, 8 + 16 * i, 0x200000); }
  return b;
}

// The watch's own firmware's partition table on a Pro Max, as JBM reads it
// (jbm/watch/vendor.h)
const PRO_MAX_FAL = [
  { name: 'secure_data', base: 0x80000, size: 0x20000 }, { name: 'upay_safety', base: 0xa0000, size: 0x20000 },
  { name: 'sys', base: 0xc0000, size: 0x200000 }, { name: 'solution_code_Y', base: 0x660000, size: 0x389000 },
  { name: 'root', base: 0xa00000, size: 0x3c20000 }, { name: 'dyn', base: 0x4620000, size: 0x1d20000 },
  { name: 'music', base: 0x6340000, size: 0x18c0000 },
];

test('the table: the Pro Max, the Pro Max+, then any other', () => {
  assert.deepEqual(WATCHES.map((w) => w.key), ['hk10promax', 'hk10promaxplus', 'unsupported']);
  assert.equal(proMax.checks, true);
  assert.equal(proMax.peer, 'hk10promax');
  assert.ok(proMax.janus);
  assert.equal(proMaxPlus.checks, true);
  assert.equal(proMaxPlus.peer, 'hk10promaxplus');
  assert.ok(proMaxPlus.janus);
  assert.equal(watchByKey('hk10ultra3'), null);
});

test('a package for the watch picked, or for another', () => {
  assert.equal(packageFor(proMax, 'hk10promax'), '');
  assert.equal(packageFor(proMax, 'hk10promaxplus'), 'HK10 Pro Max+');
  assert.equal(packageFor(proMaxPlus, 'hk10promax'), 'HK10 Pro Max');
  assert.equal(packageFor(proMax, 'hk10ultra3'), 'hk10ultra3');
  // One that does not say, as every one made by hand; and a watch nothing of is checked
  assert.equal(packageFor(proMax, null), '');
  assert.equal(packageFor(proMax, undefined), '');
  assert.equal(packageFor(unsupported, 'hk10promax'), '');
});

test('the Bluetooth name', () => {
  assert.equal(watchByName('HK10 PRO MAX '), proMax);
  // As Chrome on Linux has it, BlueZ having taken the space off
  assert.equal(watchByName('HK10 PRO MAX'), proMax);
  assert.equal(watchByName('HK10 PRO MA'), null);
  assert.equal(watchByName('HK10 PRO MAX+'), proMaxPlus);
  assert.equal(watchByName('HK10 PRO MAX+  '), proMaxPlus);
  assert.deepEqual(checkWatch(proMax, { name: 'HK10 PRO MAX ' }), { warn: [], bad: [] });
  assert.deepEqual(checkWatch(proMax, { name: 'HK10 PRO MAX' }), { warn: [], bad: [] });
  // The Pro Max+ is the page's now: the Pro Max is not it, and it is not the Pro Max
  assert.match(checkWatch(proMax, { name: 'HK10 PRO MAX+' }).bad[0], /which is the HK10 Pro Max\+$/);
  assert.deepEqual(checkWatch(proMaxPlus, { name: 'HK10 PRO MAX+' }), { warn: [], bad: [] });
  assert.match(checkWatch(proMaxPlus, { name: 'HK10 PRO MAX' }).bad[0], /which is the HK10 Pro Max$/);
  // Another HK10's own firmware: nothing for it here
  for (const name of ['HK10 PRO MAX+ Call', 'HK10 ULTRA 3']) {
    const r = checkWatch(proMax, { name });
    assert.equal(r.bad.length, 1, name);
    assert.match(r.bad[0], /not the HK10 Pro Max$/);
  }
  // JBM's name says nothing of the watch
  assert.deepEqual(checkWatch(proMax, { name: 'Janus Boot Manager' }), { warn: [], bad: [] });
  // No name: nothing to say
  assert.deepEqual(checkWatch(proMax, {}), { warn: [], bad: [] });
});

test('the ftab: read, but nothing of it checked, nor the NAND ID', () => {
  assert.deepEqual(parseFtab(proMaxDump())[4], { base: 0x2c0000, size: 0x389000 });
  assert.equal(parseFtab(proMaxDump())[1], undefined);
  assert.equal(parseFtab(new Uint8Array(2048)), null);
  // Not a mismatch: a Pro Max+'s slot B, no table at all, another chip; the name alone tells
  const plus = proMaxDump();
  put32(plus, 4 + 16 * 8, 0x62680000);
  for (const facts of [{ ftab: plus }, { ftab: new Uint8Array(2048) }, { nandId: Uint8Array.of(0xc8, 0x81, 0xc8) }])
    assert.deepEqual(checkWatch(proMax, facts), { warn: [], bad: [] });
  // Taken over: JBM's slots
  const taken = takenDump();
  assert.ok(takenOver(taken));
  assert.ok(!takenOver(proMaxDump()));
  // Its slot A begins where the watch's own does: the size tells, of either slot
  for (const i of [4, 8]) {
    const other = takenDump();
    put32(other, 8 + 16 * i, 0x389000);
    assert.ok(!takenOver(other), `partition ${i} of another size`);
  }
});

// Slots of the table, as [entry, base, size], base 0 where the entry is empty
const M2 = 0x200000, A = [4, 0x2c0000, M2], B = [8, 0x4c0000, M2], OLD_A = [4, 0xa40000, M2], OLD_B = [8, 0xc40000, M2];
const NONE = (i) => [i, 0, 0];
const table = (...slots) => {
  const b = proMaxDump();
  for (const [i, base, size] of slots) { put32(b, 4 + 16 * i, base ? 0x62000000 + base : 0); put32(b, 8 + 16 * i, size); }
  return b;
};
const VENDORS = { 'Pro Max': [[4, 0x2c0000, 0x389000], [8, 0x660000, 0x389000]], 'Pro Max+': [[4, 0x2c0000, 0x3b9000], [8, 0x680000, 0x3b9000]] };
const TABLES = {
  'JBM\'s two': ['taken over', A, B],
  'the two of a JBM from before 0.0.1': ['taken over', OLD_A, OLD_B],
  'a Pro Max\'s own': ['', ...VENDORS['Pro Max']],
  'a Pro Max+\'s own': ['', ...VENDORS['Pro Max+']],
  'none at all': ['', NONE(4), NONE(8)],
  'a little beside JBM\'s': ['', [4, 0x2a0000, M2], [8, 0x4e0000, M2]],
  // One of each
  'JBM\'s first and the old second': ['strange', A, OLD_B],
  'the old first and JBM\'s second': ['strange', OLD_A, B],
  // One alone, the other's entry empty, the watch's own or somewhere else
  ...Object.fromEntries([['JBM\'s first', A, 8], ['JBM\'s second', B, 4], ['the old first', OLD_A, 8], ['the old second', OLD_B, 4]].flatMap(([name, one, other]) => [
    [`${name} alone`, ['strange', one, NONE(other)]],
    ...Object.entries(VENDORS).map(([of, slots]) => [`${name} in a ${of}'s own`, ['strange', ...slots, one]]),
    [`${name}, the other somewhere else`, ['strange', one, [other, 0x1240000, M2]]],
  ])),
  'JBM\'s two the wrong way round': ['strange', [4, B[1], M2], [8, A[1], M2]],
  'the old two the wrong way round': ['strange', [4, OLD_B[1], M2], [8, OLD_A[1], M2]],
  // The right places, and a slot of another size
  ...Object.fromEntries([0, 0x1000, M2 - 0x20000, M2 + 1, 0x389000, 0x3b9000].flatMap((size) => Object.entries({ 'JBM\'s': [A, B], 'the old': [OLD_A, OLD_B] }).flatMap(([name, [a, b]]) => [
    [`${name} first of ${size} bytes`, ['strange', [4, a[1], size], b]], [`${name} second of ${size} bytes`, ['strange', a, [8, b[1], size]]],
    [`${name} two of ${size} bytes`, ['strange', [4, a[1], size], [8, b[1], size]]],
  ]))),
};

test('whose slots the table runs: JBM\'s at either of its places, the stock firmware\'s, or none there can be', () => {
  assert.deepEqual([TAKEN_OVER, OLD_PLACES].map((x) => x.map((p) => [p.ftab, p.base, p.size])), [[A, B], [OLD_A, OLD_B]]);
  const is = (b) => (takenOver(b) ? 'taken over' : '') + (strangeTable(b) ? 'strange' : '');
  for (const [name, [say, ...slots]] of Object.entries(TABLES)) assert.equal(is(table(...slots)), say, name);
  for (const none of [new Uint8Array(0), new Uint8Array(2048), table(OLD_A, B).subarray(0, 200)]) assert.equal(is(none), '');
});

test('the model the page does not know: claims nothing of the flash, tells JBM no model', () => {
  assert.equal(unsupported.checks, false);
  assert.equal(unsupported.peer, '');
  assert.equal(unsupported.janus, false);
  // No Bluetooth name is its: the known watches' are theirs
  for (const name of ['HK10 PRO MAX  Call', 'HK10 ULTRA 3', 'Janus Boot Manager'])
    assert.equal(watchByName(name), null, name);
});

test('nothing is checked: any watch, JBM deciding', () => {
  const facts = [
    {},
    { name: 'HK10 PRO MAX+' },
    { name: 'HK10 PRO MAX' },
    { model: 'unknown' },
    { model: 'hk10promax', nandId: Uint8Array.of(0x3c, 0xd1, 0xd1), ftab: proMaxDump() },
    { nandId: Uint8Array.of(0xc8, 0xa1, 0x48) },
    { ftab: new Uint8Array(2048) },
  ];
  for (const f of facts) {
    const r = checkWatch(unsupported, f);
    assert.deepEqual(r.bad, [], JSON.stringify(f));
    assert.equal(r.warn.length, 1);
    assert.match(r.warn[0], /a model the page does not know/);
  }
});

atBoth('the ftab read from JBM, and the picked watch in the file', async (link) => {
  const b = new BackupReceiver(await link(new ModelLink(244)), { watch: 'hk10promax' });
  await b.info();
  const two = await b.peek(1, 2);
  assert.deepEqual(two, new Uint8Array([...nandPage(1).data, ...nandPage(2).data]));
  // Read past a peek, the backup is still whole and in order
  await b.run();
  await b.end(true);
  const parts = b.fileParts();
  const file = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
  let o = 0;
  for (const p of parts) { file.set(p, o); o += p.length; }
  const { geometry, pages } = parseBackup(file);
  assert.equal(geometry.watch, 'hk10promax');
  assert.equal(pages.length, NAND.pagesPerBlock * NAND.blocks);
  // The made-up NAND holds no ftab
  assert.equal(parseFtab(two), null);
});

atBoth("JBM's own take", async (link) => {
  const d = await askDevice(await link(new ModelLink(244)), 'hk10promax');
  assert.deepEqual(d, { model: DEVICE.model, version: DEVICE.version, nandId: DEVICE.nandId, ftab: DEVICE.ftab,
    janus: false, info: 7, nand: DEVICE.nand, ramLoad: true, resources: false, gate: false, moves: false, vendor: null, parts: [] });
  const answering = (body) => link(new ModelLink(244, { answers: { [0x88]: () => [{ id: 0x89, size: 0, code: 0, body }] } }));
  // From version 6 the whole version, past the 31 bytes before, and the watch's own firmware read
  const full = 'Janus Boot Manager 0.0.1-0123456-dirty';
  const vendor = { name: 'HK10 PRO MAX ', typeId: 6248, version: '3.03', parts: PRO_MAX_FAL };
  const v6 = deviceInfoMessage(true, false, vendor).slice(4);
  for (let i = 0; i < full.length; i++) v6[349 + i] = full.charCodeAt(i);
  const d6 = await askDevice(await answering(v6), '');
  assert.equal(d6.version, full);
  assert.deepEqual(d6.vendor, { name: 'HK10 PRO MAX ', typeId: 6248, version: '3.03' });
  assert.deepEqual(d6.parts, PRO_MAX_FAL);
  // A JanusOS of version 7 that says which JBM is beside it, and the same of version 6, which ends
  // before that: this page takes both for the same watch
  const v7 = deviceInfoMessage(true, true, vendor, '0.0.1-0123456').slice(4);
  assert.equal(v7.length, 1010);
  const d7 = await askDevice(await answering(v7), '');
  const cut = v7.slice(0, 962);
  cut[2] = 6;
  assert.deepEqual({ ...d7, info: 6 }, await askDevice(await answering(cut), ''));
  assert.deepEqual([d7.version, d7.janus, d7.vendor?.name, d7.parts.length], [DEVICE.version, true, 'HK10 PRO MAX ', PRO_MAX_FAL.length]);
  // Version 5: the version of 32, the watch's own firmware not read
  const v5 = deviceInfoMessage().slice(4, 4 + 349);
  v5[2] = 5;
  const d5 = await askDevice(await answering(v5), '');
  assert.equal(d5.version, DEVICE.version);
  assert.deepEqual([d5.vendor, d5.parts, d5.ramLoad], [null, [], true]);
  // Without the flag: no program into RAM
  const off = deviceInfoMessage().slice(4);
  off[348] = 0;
  assert.equal((await askDevice(await answering(off), '')).ramLoad, false);
  // The gate, and JBM and JanusOS at two addresses, each by a flag of its own
  for (const [flags, gate, moves] of [[4, true, false], [12, true, true], [8, false, true], [0xf3, false, false]]) {
    off[348] = flags;
    const g = await askDevice(await answering(off), '');
    assert.deepEqual([g.gate, g.moves], [gate, moves]);
  }
  // A JBM older than version 5: no flags, whatever follows the geometry, nor in 348 bytes
  const v4 = deviceInfoMessage().slice(4);
  v4[2] = 4;
  const v4d = await askDevice(await answering(v4), '');
  assert.equal(v4d.ramLoad, false);
  assert.deepEqual(v4d.nand, DEVICE.nand);
  assert.equal((await askDevice(await answering(v4.slice(0, 348)), '')).ramLoad, false);
  // Older than version 4: no geometry, whatever follows the ftab
  const v3 = deviceInfoMessage().slice(4);
  v3[2] = 3;
  const old = await askDevice(await answering(v3), '');
  assert.equal(old.info, 3);
  assert.equal(old.nand, null);
  assert.equal(old.ramLoad, false);
  // JanusOS answering instead, which tells no NAND ID nor geometry: not a mismatch
  const j = await askDevice(await link(new ModelLink(244, { device: 'janus' })), '');
  assert.equal(j.janus, true);
  assert.equal(j.nand, null);
  assert.deepEqual(checkWatch(proMax, { model: 'hk10promax', nandId: new Uint8Array(0) }), { warn: [], bad: [] });
  // Not ready, or no answer at all (the watch's own firmware): nothing known
  assert.equal(await askDevice(await link(new ModelLink(244, { device: 'none' })), '', { tries: 2, pollMs: 1 }), null);
  assert.equal(await askDevice(await link(new ModelLink(244, { answers: { [0x88]: () => [] } })), '', { timeoutMs: 20 }), null);

  assert.deepEqual(checkWatch(proMax, { model: 'hk10promax' }), { warn: [], bad: [] });
  assert.deepEqual(checkWatch(proMaxPlus, { model: 'hk10promaxplus' }), { warn: [], bad: [] });
  assert.match(checkWatch(proMax, { model: 'hk10promaxplus' }).bad[0], /takes the watch for the HK10 Pro Max\+$/);
  // Any other, an Ultra 3's too, is one JBM does not know
  assert.match(checkWatch(proMax, { model: 'unknown' }).bad[0], /cannot tell the model/);
});

test('the partitions to back up: the stock firmware\'s table and the ftab\'s rows, the watch\'s own', () => {
  // The table and the ftab: slot B is the table's solution_code_Y, by both names
  const pm = partsOf(PRO_MAX_FAL, proMaxDump());
  assert.deepEqual(pm.map((p) => [p.name, p.base, p.size]), [
    ['ftab', 0x0, 0x20000], ['bootloader', 0x60000, 0x10000], ['secure_data', 0x80000, 0x20000],
    ['upay_safety', 0xa0000, 0x20000], ['sys', 0xc0000, 0x200000], ['slot A', 0x2c0000, 0x389000],
    ['slot B (solution_code_Y)', 0x660000, 0x389000], ['root', 0xa00000, 0x3c20000],
    ['dyn', 0x4620000, 0x1d20000], ['music', 0x6340000, 0x18c0000]]);
  // The table without the ftab read: the table alone
  assert.deepEqual(partsOf(PRO_MAX_FAL, undefined).map((p) => p.name), PRO_MAX_FAL.map((p) => p.name));
  // No table read: none, the whole chip only, whatever the ftab
  assert.deepEqual(partsOf([], proMaxDump()), []);
  assert.deepEqual(partsOf(undefined, proMaxDump()), []);
  // Taken over: none either, the slots JBM's
  const taken = takenDump();
  assert.deepEqual(partsOf(PRO_MAX_FAL, taken), []);
  assert.deepEqual(partsOf(PRO_MAX_FAL, table(OLD_A, OLD_B)), []);
});
