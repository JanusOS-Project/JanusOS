#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the web page makes of packages (tools/webota/src/), by its own code, for verify.py:
 *
 *   read.mjs PACKAGE.zip...
 *
 * prints a list in JSON, for each package its kind, version, program and model (kind.js), and of
 * each image in it the id, its length and SHA-256, the images' bytes as the watch writes them: of
 * /sys sent in pages, the whole image made again from them.
 */
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';

import { packageKind } from '../webota/src/kind.js';
import { checkHcpu, imageData, readPackage, unsparse } from '../webota/src/package.js';
import { IMG } from '../webota/src/protocol.js';

async function read(path) {
  const pkg = await readPackage(readFileSync(path));
  const images = pkg.images.map((i) => {
    const sent = imageData(i.body);
    const data = i.id === IMG.SYS_SPARSE ? unsparse(sent).data : sent;
    const program = i.id === IMG.HCPU || i.id === IMG.JBM || i.id === IMG.RAM;
    return {
      id: i.id, sys: i.id === IMG.SYS_SPARSE || i.id === IMG.RES, length: data.length,
      sha256: createHash('sha256').update(data).digest('hex'),
      // Why the page would not send it as a program
      why: program ? checkHcpu(i.body).why : '',
    };
  });
  return { path, ...packageKind(pkg), images };
}

try {
  const out = [];
  for (const path of process.argv.slice(2)) out.push(await read(path));
  console.log(JSON.stringify(out));
} catch (e) {
  console.error(e.message);
  process.exit(1);
}
