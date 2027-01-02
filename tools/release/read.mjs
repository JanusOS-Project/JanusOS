#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a web page makes of packages, by its own code, for verify.py:
 *
 *   read.mjs [--lib DIR] PACKAGE.zip...
 *
 * That of the browser tools, tools/webota/src/, or with --lib the page people install from, DIR
 * the lib/ of a checkout of Janus-WebOTA. Each of them has readPackage(), imageData(), unsparse(),
 * checkHcpu(), packageKind() and IMG. Two things differ there: readPackage() is given what inflates,
 * as the page and the phone app each have their own, and checkHcpu() says no more than that it is
 * not ok.
 *
 * prints a list in JSON, for each package its kind, version, program and model (kind.js), and of
 * each image in it the id, its length and SHA-256, the images' bytes as the watch writes them: of
 * /sys sent in pages, the whole image made again from them.
 */
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';
import { inflateRawSync } from 'node:zlib';

// What is asked of a file of the library, all of it there or an error that says what is not
async function from(dir, file, ...names) {
  const has = await import(new URL(file, dir).href);
  for (const name of names) if (!(name in has)) throw new Error(`${file} has no ${name}`);
  return has;
}

async function library(dir) {
  return {
    ...await from(dir, 'kind.js', 'packageKind'),
    ...await from(dir, 'package.js', 'checkHcpu', 'imageData', 'readPackage', 'unsparse'),
    ...await from(dir, 'protocol.js', 'IMG'),
  };
}

function whyNot({ ok, why }) {
  return ok ? '' : why || 'not linked for the watch';
}

async function read({ packageKind, checkHcpu, imageData, readPackage, unsparse, IMG }, path) {
  const pkg = await readPackage(readFileSync(path), inflateRawSync);
  const images = pkg.images.map((i) => {
    const sent = imageData(i.body);
    const data = i.id === IMG.SYS_SPARSE ? unsparse(sent).data : sent;
    const program = i.id === IMG.HCPU || i.id === IMG.JBM || i.id === IMG.RAM;
    return {
      id: i.id, sys: i.id === IMG.SYS_SPARSE || i.id === IMG.RES, length: data.length,
      sha256: createHash('sha256').update(data).digest('hex'),
      // Why the page would not send it as a program
      why: program ? whyNot(checkHcpu(i.body)) : '',
    };
  });
  return { path, ...packageKind(pkg), images };
}

try {
  const { values, positionals } = parseArgs({ options: { lib: { type: 'string' } }, allowPositionals: true });
  const lib = await library(values.lib ? pathToFileURL(`${resolve(values.lib)}/`) : new URL('../webota/src/', import.meta.url));
  const out = [];
  for (const path of positionals) out.push(await read(lib, path));
  console.log(JSON.stringify(out));
} catch (e) {
  console.error(e.message);
  process.exit(1);
}
