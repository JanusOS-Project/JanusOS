#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Make a package for the watch, as the watch's own firmware and JBM take them:
 *
 *   mkpkg.mjs --hcpu zephyr.bin [--res sys.img [--res-whole]] [--model KEY] [--keys DIR] -o janus.zip
 *   mkpkg.mjs --jbm zephyr.bin [--model KEY] [--keys DIR] -o jbm-update.zip
 *   mkpkg.mjs --ram zephyr.bin [--model KEY] [--keys DIR] -o ram.zip
 *
 * --hcpu is the main program (Janus, or JBM for the watch's own firmware), --res Janus's
 * /sys image, sent in pages, those not all 0xff only (image 11, package.js's sparse()), or whole
 * with --res-whole (image 3), for a JBM from before pages (device info version 1);
 * --jbm JBM's own update, for a JBM that runs; --ram a program for JBM
 * to load into RAM and start there, nothing written, for development
 * (jbm/jobs/ram.h). --model is the watch the program is built for, hk10promax or
 * hk10promaxplus (src/watches.js): the page then does not send it to the other. A program for
 * RAM may be for an hk10ultra3 as well, which the page knows nothing of: it sends such a
 * package to neither of those two, and to a watch of a model it does not know. --keys is
 * SiFli's sifli02 key directory (s01.bin, sig_hash.bin, sig_pri.pem): the SDK's
 * tools/secureboot/sifli02, by default $SIFLI02_KEYS. The keys are SiFli's published
 * example keys; they are not kept in this repository.
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { parseArgs } from 'node:util';

import { IMG } from './src/protocol.js';
import { packageKind } from './src/kind.js';
import { makePackage, readPackage, sparse, writeZip, STOCK_VERSIONS } from './src/package.js';
import { WATCHES } from './src/watches.js';

// The watches JanusOS runs on from RAM alone: nothing is installed on them
const RAM_MODELS = ['hk10ultra3'];

// What --model may say of a package, for RAM or to install
export function modelsOf(ram) {
  return [...WATCHES.filter((w) => w.janus).map((w) => w.key), ...(ram ? RAM_MODELS : [])];
}

export function loadKeys(dir) {
  return {
    root: new Uint8Array(readFileSync(join(dir, 's01.bin'))),
    sigHash: new Uint8Array(readFileSync(join(dir, 'sig_hash.bin'))),
    privateKey: readFileSync(join(dir, 'sig_pri.pem'), 'utf8'),
  };
}

export function keyDir(given) {
  const dir = given || process.env.SIFLI02_KEYS;
  if (!dir) throw new Error('no key directory: give --keys or set SIFLI02_KEYS');
  return dir;
}

async function main() {
  const { values } = parseArgs({
    options: {
      hcpu: { type: 'string' }, res: { type: 'string' }, keys: { type: 'string' },
      'res-whole': { type: 'boolean' },
      jbm: { type: 'string' }, ram: { type: 'string' }, model: { type: 'string' },
      output: { type: 'string', short: 'o' },
      'fw-version': { type: 'string' },
    },
  });
  const main = [['hcpu', IMG.HCPU], ['jbm', IMG.JBM], ['ram', IMG.RAM]]
    .filter(([k]) => values[k]);
  if (main.length !== 1 || (values.res && !values.hcpu) || (values['res-whole'] && !values.res) ||
      !values.output) {
    console.error('usage: mkpkg.mjs --hcpu zephyr.bin [--res sys.img [--res-whole]] [--model KEY] [--keys DIR] -o out.zip\n' +
      '       mkpkg.mjs --jbm|--ram zephyr.bin [--model KEY] [--keys DIR] -o out.zip');
    process.exit(2);
  }
  const models = modelsOf(!!values.ram);
  if (values.model !== undefined && !models.includes(values.model))
    throw new Error(`no model ${values.model}: ${models.join(', ')}`);
  const [[key, id]] = main;
  const images = [{ id, data: new Uint8Array(readFileSync(values[key])) }];
  if (values.res) {
    const sys = new Uint8Array(readFileSync(values.res));
    images.push(values['res-whole'] ? { id: IMG.RES, data: sys } : { id: IMG.SYS_SPARSE, data: sparse(sys) });
  }
  const versions = { ...STOCK_VERSIONS };
  if (values['fw-version']) versions.fw = Number(values['fw-version']);
  const files = await makePackage(images, loadKeys(keyDir(values.keys)), versions, {}, values.model);
  const zip = writeZip(files);
  writeFileSync(values.output, zip);
  console.log(`${values.output}: ${images.map((i) => `image ${i.id} ${i.data.length} bytes`).join(', ')}`);
  if (!values.ram) return;
  const { program, version } = packageKind(await readPackage(zip));
  if (program === 'janus' && !/\+(ram|record)/.test(version))
    console.error(`WARNING: JanusOS ${version} is no RAM image: run from RAM it writes the flash like an installed one ` +
      '(docs/development/ram-image.md)');
}

if (import.meta.url === `file://${process.argv[1]}`) main().catch((e) => { console.error(e.message); process.exit(1); });
