// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The framing: messages through fragments and back, at every size a link may have.
 */
import assert from 'node:assert/strict';
import test from 'node:test';

import { Reassembler, crc32, fragments, message, parseMessage } from '../src/protocol.js';

test('fragments put back together', () => {
  for (const mtu of [20, 23, 100, 244, 512]) {
    for (const len of [0, 1, 15, 16, 17, mtu - 8, mtu - 4, mtu, 2090, 4400]) {
      const body = Uint8Array.from({ length: len }, (_, i) => (i * 31 + len) & 0xff);
      const m = message(0x1234, body);
      const fs = fragments(m, mtu);
      assert.ok(fs.every((f) => f.length <= mtu), `mtu ${mtu}`);
      const rx = new Reassembler();
      const got = fs.map((f) => rx.push(f));
      assert.ok(got.slice(0, -1).every((g) => g === null));
      const p = parseMessage(got.at(-1));
      assert.equal(p.id, 0x1234);
      assert.deepEqual(p.body, body);
    }
  }
});

test('a fragment that does not add up is dropped', () => {
  const fs = fragments(message(1, new Uint8Array(500)), 100);
  const rx = new Reassembler();
  rx.push(fs[0]);
  // The last one, with the middle ones missing
  assert.equal(rx.push(fs.at(-1)), null);
});

test('CRC-32 as zlib has it', () => {
  assert.equal(crc32(new TextEncoder().encode('123456789')), 0xcbf43926);
  const a = new Uint8Array([1, 2, 3]), b = new Uint8Array([4, 5]);
  assert.equal(crc32(b, crc32(a)), crc32(new Uint8Array([1, 2, 3, 4, 5])));
});
