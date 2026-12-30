// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
import assert from 'node:assert/strict';
import test from 'node:test';
import { Resources } from '../src/resources.js';
import { MSG, crc32, u32 } from '../src/protocol.js';

test('a UTF-8 path and consecutive chunks followed by the size and CRC', async () => {
  const client = new Resources({});
  const path = 'faces/表盘/face.xml';
  const data = Uint8Array.from({ length: 4300 }, (_, i) => i & 255);
  const operations = [];
  client.ep.request = async (id, b, reply) => {
    assert.deepEqual([id, reply], [MSG.RESOURCE, MSG.RESOURCE_RSP]);
    const pos = u32(b, 1), body = b.slice(6 + b[5]);
    assert.equal(new TextDecoder().decode(b.slice(6, 6 + b[5])), path);
    operations.push([b[0], pos]);
    if (b[0] === 3) assert.deepEqual(body, data.slice(pos, pos + 2048));
    else assert.equal(u32(body, 0), crc32(data));
    return { body: Uint8Array.of(0, 0) };
  };
  await client.upload(path, data);
  assert.deepEqual(operations, [[3, 0], [3, 2048], [3, 4096], [4, 4300]]);
});

test('invalid paths never reach the link, failed writes never commit', async () => {
  const client = new Resources({});
  let sent = 0;
  client.ep.request = async () => { sent++; return { body: Uint8Array.of(5, 0) }; };
  for (const p of ['system/../settings/run', '/sys/fonts', 'faces//f', 'apps/a\\b', 'system/a\0b'])
    await assert.rejects(client.remove(p), /relative/);
  assert.equal(sent, 0);
  await assert.rejects(client.upload('images/i', new Uint8Array(2111)), /error 5/);
  assert.equal(sent, 1);
});
