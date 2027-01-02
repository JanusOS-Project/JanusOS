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
 * (jbm/jobs/ram.h). --model is the watch the program is built for, hk10promax, hk10promaxplus
 * or hk10ultra3 (src/watches.js). Each has programs of its own, and the page sends a package to
 * the watch it is for alone: one that does not say goes to none of the three. A JanusOS has in it
 * which it was built for: that is taken without --model, and another one is refused. A JBM does
 * not say it: --model has to be right. A program linked for QEMU is asked nothing. --keys is
 * SiFli's sifli02 key directory (s01.bin, sig_hash.bin, sig_pri.pem): the SDK's
 * tools/secureboot/sifli02, by default $SIFLI02_KEYS. The keys are SiFli's published
 * example keys; they are not kept in this repository.
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { parseArgs } from 'node:util';

import { IMG, PACKET_HEAD } from './src/protocol.js';
import { packageKind, programIn } from './src/kind.js';
import { checkHcpu, makePackage, readPackage, sparse, writeZip, STOCK_VERSIONS } from './src/package.js';
import { WATCHES } from './src/watches.js';

// What --model may say of a package, to install or for RAM
export const MODELS = WATCHES.filter((w) => w.janus).map((w) => w.key);

/*
 * The watch to write into the package of a program, given what --model says, undefined for nothing. A JanusOS
 * has the key of its own watch as a string (CONFIG_JANUS_MODEL); a JBM those of all it knows. Throws where the
 * two differ, or the key is none. Of a program that is not linked for a watch, given as it is
 */
export function modelOf(program, given) {
  if (given !== undefined && !MODELS.includes(given)) throw new Error(`no model ${given}: ${MODELS.join(', ')}`);
  const head = new Uint8Array(PACKET_HEAD + 8);
  head.set(program.subarray(0, 8), PACKET_HEAD);
  if (!checkHcpu(head).ok) return given;
  const bytes = Buffer.from(program.buffer, program.byteOffset, program.length);
  const own = programIn(program).program === 'janus' ? MODELS.find((key) => bytes.includes(`\0${key}\0`)) : undefined;
  if (given !== undefined && own !== undefined && given !== own) throw new Error(`this JanusOS is built for the model ${own}, not ${given}`);
  return given ?? own;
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
  const [[key, id]] = main;
  const images = [{ id, data: new Uint8Array(readFileSync(values[key])) }];
  const model = modelOf(images[0].data, values.model);
  if (values.res) {
    const sys = new Uint8Array(readFileSync(values.res));
    images.push(values['res-whole'] ? { id: IMG.RES, data: sys } : { id: IMG.SYS_SPARSE, data: sparse(sys) });
  }
  const versions = { ...STOCK_VERSIONS };
  if (values['fw-version']) versions.fw = Number(values['fw-version']);
  const files = await makePackage(images, loadKeys(keyDir(values.keys)), versions, {}, model);
  const zip = writeZip(files);
  writeFileSync(values.output, zip);
  console.log(`${values.output}: ${images.map((i) => `image ${i.id} ${i.data.length} bytes`).join(', ')}${model ? `, for the model ${model}` : ''}`);
  const pkg = await readPackage(zip);
  if (!model && checkHcpu(pkg.images[0].body).ok)
    console.error('WARNING: the package does not say which watch it is for: the page sends it to none it knows. Give --model');
  if (!values.ram) return;
  const { program, version } = packageKind(pkg);
  if (program === 'janus' && !/\+(ram|record|pulse)/.test(version))
    console.error(`WARNING: JanusOS ${version} is no RAM image: run from RAM it writes the flash like an installed one ` +
      '(docs/development/ram-image.md)');
}

if (import.meta.url === `file://${process.argv[1]}`) main().catch((e) => { console.error(e.message); process.exit(1); });
