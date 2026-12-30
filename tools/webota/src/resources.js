// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
import { Endpoint, MSG, crc32, put32, u16, u32 } from './protocol.js';

const LIST = 1, READ = 2, PUT = 3, COMMIT = 4, REMOVE = 5;
const limit = 8 * 1024 * 1024;
const encoder = new TextEncoder();
const decoder = new TextDecoder('utf-8', { fatal: true });

export class Resources {
  constructor(link) {
    this.ep = new Endpoint(link, { timeoutMs: 15000 });
  }

  async request(op, path, offset = 0, bytes = new Uint8Array()) {
    const name = encoder.encode(path);
    if (name.length > 192 || (path && path.split('/').some(p => !p || p.startsWith('.') || /[:\\\x00-\x1f]/.test(p))))
      throw new Error('Use a relative resource path of at most 192 bytes');
    const body = new Uint8Array(6 + name.length + bytes.length);
    body[0] = op;
    put32(body, 1, offset);
    body[5] = name.length;
    body.set(name, 6);
    body.set(bytes, 6 + name.length);
    const r = await this.ep.request(MSG.RESOURCE, body, MSG.RESOURCE_RSP);
    if (r.body.length < 2) throw new Error('Short resource response');
    const err = u16(r.body, 0);
    if (err) throw new Error(`/user/${path} (filesystem error ${err})`);
    return r.body.slice(2);
  }

  async list(path = '') {
    const entries = [];
    for (;;) {
      const data = await this.request(LIST, path, entries.length);
      if (!data.length) return entries;
      if (data.length < 6) throw new Error('Incomplete directory entry');
      entries.push({ name: decoder.decode(data.subarray(5)), dir: !!data[0], size: u32(data, 1) });
    }
  }

  async read(path) {
    const chunks = [];
    let offset = 0;
    for (;;) {
      const part = await this.request(READ, path, offset);
      if (!part.length) return new Uint8Array(await new Blob(chunks).arrayBuffer());
      offset += part.length;
      if (offset > limit) throw new Error('Resource exceeds 8 MiB');
      chunks.push(part);
    }
  }

  async upload(path, data, progress = () => {}) {
    if (!data.length || data.length > limit) throw new Error('Select a nonempty file up to 8 MiB');
    for (let i = 0; i < data.length; i += 2048) {
      const part = data.subarray(i, i + 2048);
      await this.request(PUT, path, i, part);
      progress(i + part.length, data.length);
    }
    const checksum = new Uint8Array(4);
    put32(checksum, 0, crc32(data));
    await this.request(COMMIT, path, data.length, checksum);
  }

  remove(path) {
    return this.request(REMOVE, path);
  }
}
