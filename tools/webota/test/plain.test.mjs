// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A watch without the gate, as every one with an older program is, gets from the page what it got
 * before there was one (plain.mjs), whatever goes wrong, and does all it did.
 */
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

import { WAYS } from './cases.mjs';
import { sent } from './plain.mjs';
import { go } from './user.mjs';

const BEFORE = JSON.parse(readFileSync(new URL('plain.json', import.meta.url)));

for (const way of Object.keys(WAYS)) {
  test(`${way}: not one byte else`, async () => {
    assert.ok((await go(WAYS[way])).ok);
    assert.deepEqual(await sent(way), BEFORE[way]);
  });
}
