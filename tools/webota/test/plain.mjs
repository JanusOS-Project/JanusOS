#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the page sends a watch without the gate, each write of every fourth case (cases.mjs), as one sum a way.
 * plain.json has those of the page before it knew the session: a watch with an older program gets not
 * one byte that it did not get then, which plain.test.mjs holds the page to. Only an update from JanusOS
 * has changed: it stops at the menu of such a JBM, which is to be updated first, and the user goes on from
 * there. Made again, from the page's own modules, only by a change that is meant to send such watches
 * something else:
 *
 *   plain.mjs [SRC] > plain.json     SRC another directory of the page's modules than ../src
 */
import { createHash } from 'node:crypto';
import { resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

import { WAYS, faults } from './cases.mjs';
import { go } from './user.mjs';

export async function sent(way, src) {
  const h = createHash('sha256');
  const list = [...faults(way, await go({ ...WAYS[way], src }))].filter((c, i) => i % 4 === 0);
  for (const [name, o] of list) {
    const r = await go({ ...o, src });
    // The link each went over, and in its order; not when, which is no byte
    h.update(JSON.stringify([name, r.wire.map(([, link, bytes]) => [link, bytes])]));
  }
  return { cases: list.length, sha256: h.digest('hex') };
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const src = process.argv[2] && pathToFileURL(`${resolve(process.argv[2])}/`);
  const out = {};
  for (const way of Object.keys(WAYS)) out[way] = await sent(way, src);
  process.stdout.write(`${JSON.stringify(out, null, 2)}\n`);
  process.exit(0);
}
