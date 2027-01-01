// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Packages made, zipped and read back; and the recordings in tests/dfu/rec/ as record.mjs
 * makes them now. Both need SiFli's sifli02 keys ($SIFLI02_KEYS) and are skipped without.
 */
import assert from 'node:assert/strict';
import { generateKeyPairSync, randomBytes } from 'node:crypto';
import { existsSync, readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import test from 'node:test';

import { SPARSE_END, SPARSE_MAGIC, checkHcpu, imageData, makePackage, readPackage, sparse, unsparse,
  writeZip } from '../src/package.js';
import { packageKind } from '../src/kind.js';
import { IMG, PACKET_HEAD, put32, u32 } from '../src/protocol.js';
import { MODELS, loadKeys, modelOf } from '../mkpkg.mjs';
import { scenarios, testImages } from '../record.mjs';

const keys = process.env.SIFLI02_KEYS;
const skip = keys ? false : 'SIFLI02_KEYS not set';
const recDir = new URL('../../../tests/dfu/rec/', import.meta.url).pathname;

test('a package read back', { skip }, async () => {
  const images = testImages();
  const zip = writeZip(await makePackage(images, loadKeys(keys)));
  const pkg = await readPackage(zip.buffer);
  assert.equal(pkg.ctrl.length, 32 + 50 + 263 * 2 + 256);
  assert.deepEqual(pkg.images.map((i) => i.id), [IMG.HCPU, IMG.RES]);
  pkg.images.forEach((img, k) => assert.deepEqual(imageData(img.body), images[k].data));
  assert.equal(pkg.ini.common.flash_type, 'nand');
  // The test pattern is no program for the watch
  assert.equal(checkHcpu(pkg.images[0].body).ok, false);
});

test('a package says which watch it is for, or does not', async () => {
  // Signed with a key of its own: nothing here checks it
  const { privateKey } = generateKeyPairSync('rsa', { modulusLength: 2048 });
  const own = { root: randomBytes(32), sigHash: randomBytes(32), privateKey: privateKey.export({ type: 'pkcs1', format: 'pem' }) };
  const program = new Uint8Array(5000);
  program.set(new TextEncoder().encode('JanusOS 0.0.1+trace\0'), 3000);
  const kind = async (model) => packageKind(await readPackage(writeZip(
    await makePackage([{ id: IMG.HCPU, data: program }], own, undefined, {}, model)).buffer));
  assert.deepEqual(await kind('hk10promaxplus'),
    { kind: 'code', program: 'janus', version: '0.0.1+trace', model: 'hk10promaxplus' });
  assert.equal((await kind(undefined)).model, null);
});

test('the watch a package is for: as it is told, and as JanusOS has it', () => {
  assert.deepEqual(MODELS, ['hk10promax', 'hk10promaxplus', 'hk10ultra3']);
  // Linked for the watch, or for QEMU
  const linked = (reset, ...strings) => {
    const d = new Uint8Array(5000).fill(0x5a);
    put32(d, 0, 0x60639a30);
    put32(d, 4, reset);
    d.set(new TextEncoder().encode(`\0${strings.join('\0')}\0`), 3001);
    return d;
  };
  const WATCH = 0x100038f9, QEMU = 0x401;
  for (const own of MODELS) {
    const janus = linked(WATCH, 'JanusOS 0.0.1', own);
    assert.equal(modelOf(janus, undefined), own);
    for (const given of MODELS) {
      if (given === own) assert.equal(modelOf(janus, given), own);
      else assert.throws(() => modelOf(janus, given), new RegExp(`built for the model ${own}, not ${given}$`));
      // The end-to-end tests make one that says another watch on purpose
      assert.equal(modelOf(linked(QEMU, 'JanusOS 0.0.1', own), given), given);
    }
    assert.equal(modelOf(linked(QEMU, 'JanusOS 0.0.1', own), undefined), undefined);
  }
  // A JBM has the keys of all it knows, or of one: it does not say whose it is
  for (const keys of [MODELS, ['hk10promax'], []]) {
    const jbm = linked(WATCH, 'Janus Boot Manager 0.0.1', ...keys);
    assert.equal(modelOf(jbm, undefined), undefined);
    assert.equal(modelOf(jbm, 'hk10ultra3'), 'hk10ultra3');
  }
  for (const none of ['', 'hk10', 'unsupported']) assert.throws(() => modelOf(linked(WATCH), none), /no model/);
});

test('/sys in pages: pages of 0xff left out wherever they are, and put back', () => {
  // 10 pages and 100 bytes: pages 0, 5 and 10 with bytes, page 6 all 0xff but its last
  const page = 2048, data = new Uint8Array(10 * page + 100).fill(0xff);
  data.fill(1, 0, page);
  data.fill(2, 5 * page, 6 * page);
  data[7 * page - 1] = 3;
  data.fill(4, 10 * page);
  const form = sparse(data);
  assert.equal(u32(form, 0), SPARSE_MAGIC);
  assert.equal(u32(form, 4), data.length);
  assert.equal(u32(form, 8), page);
  assert.equal(form.length, 16 + 3 * (4 + page) + 4 + 100 + 4);
  assert.deepEqual([0, 1, 2, 3].map((k) => u32(form, 16 + k * (4 + page))), [0, 5 * page, 6 * page, 10 * page]);
  assert.equal(u32(form, form.length - 4), SPARSE_END);
  const back = unsparse(form);
  assert.deepEqual(back.data, data);
  assert.equal(back.pages, 4);
  // All 0xff: the head and the end alone
  assert.equal(sparse(new Uint8Array(5000).fill(0xff)).length, 20);
  // Broken: a page out of order, bytes past the end
  const bad = form.slice();
  put32(bad, 16 + (4 + page), 0);
  assert.throws(() => unsparse(bad));
  assert.throws(() => unsparse(new Uint8Array([...form, 0])));
  // A page size of 0, or no end: refused, not read for ever
  const zero = form.slice();
  put32(zero, 8, 0);
  assert.throws(() => unsparse(zero));
  assert.throws(() => unsparse(form.subarray(0, form.length - 4)));
});

test('a program for the watch, its stack in SRAM or PSRAM', () => {
  const body = (sp, reset) => {
    const b = new Uint8Array(PACKET_HEAD + 8);
    put32(b, PACKET_HEAD, sp);
    put32(b, PACKET_HEAD + 4, reset);
    return b;
  };
  // As JanusOS and JBM are linked, and as the watch's own firmware is
  assert.ok(checkHcpu(body(0x60639a30, 0x100038f9)).ok);
  assert.ok(checkHcpu(body(0x20044000, 0x10020001)).ok);
  assert.equal(checkHcpu(body(0x30000000, 0x10000001)).ok, false);
  assert.equal(checkHcpu(body(0x60000000, 0x60000001)).ok, false);
});

test('the recordings are those record.mjs makes', { skip }, async () => {
  const recs = await scenarios(loadKeys(keys));
  const files = readdirSync(recDir).filter((f) => f.endsWith('.rec')).sort();
  assert.deepEqual(files, Object.keys(recs).map((n) => `${n}.rec`).sort());
  for (const [name, rec] of Object.entries(recs))
    assert.deepEqual(new Uint8Array(readFileSync(join(recDir, `${name}.rec`))), rec, name);
});

// The watch's own update package, where it is (not in this repository): read, linked for the watch
const stock = process.env.STOCK_OTA_ZIP;
test('the stock package', { skip: stock && existsSync(stock) ? false : 'STOCK_OTA_ZIP not set' }, async () => {
  const pkg = await readPackage(readFileSync(stock).buffer);
  assert.equal(pkg.ctrl.length, 601);
  assert.equal(pkg.images[0].id, IMG.HCPU);
  assert.ok(checkHcpu(pkg.images[0].body).ok);
});
