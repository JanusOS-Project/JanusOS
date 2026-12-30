// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The link's session (src/session.js) against the vectors its two sides share, dfu/vectors/session.json;
 * the watch's side the other tests have (watch-session.mjs) against the same ones.
 */
import assert from 'node:assert/strict';
import { createECDH, webcrypto } from 'node:crypto';
import { readFileSync } from 'node:fs';
import test from 'node:test';

import { MSG, fragments, message, parseMessage, sendMessage } from '../src/protocol.js';
import { Frames, Opener, Sealer, Session, commitment, keyId, pairing, proof, publicKey, sendingKeys } from '../src/session.js';
import { Clock } from './clock.mjs';
import { WatchSession, WatchTrust, untrusted } from './watch-session.mjs';

const V = JSON.parse(readFileSync(new URL('../../../dfu/vectors/session.json', import.meta.url)));
const { subtle } = webcrypto;
const un = (hex) => new Uint8Array(Buffer.from(hex, 'hex'));
const hex = (b) => Buffer.from(b).toString('hex');

const b64 = (b) => Buffer.from(b).toString('base64url');
// A private key of the vectors with its public one, as Web Crypto takes it
const privateKey = (d, pub) => subtle.importKey('jwk', { kty: 'EC', crv: 'P-256', d: b64(un(d)), x: b64(pub.subarray(1, 33)), y: b64(pub.subarray(33, 65)) },
  { name: 'ECDH', namedCurve: 'P-256' }, true, ['deriveBits']);
const hmacKey = (k) => subtle.importKey('raw', un(k), { name: 'HMAC', hash: 'SHA-256' }, false, ['sign']);
const aesKey = (k, use) => subtle.importKey('raw', un(k), 'AES-GCM', true, [use]);
const raw = async (key, m, use) => hex(new Uint8Array(await subtle[use]({ name: 'AES-GCM', iv: new Uint8Array(12) }, key, m)));

for (const v of V.pair) {
  test(`a pairing: ${v.name}`, async () => {
    const pair = un(v.pair), B = un(v.watch_public), na = un(v.client_nonce), nb = un(v.watch_nonce);
    assert.equal(hex(await commitment(webcrypto, pair, B, nb)), v.commitment);
    const r = await pairing(webcrypto, { pair, mine: await privateKey(v.client_private, pair.subarray(2)), theirs: await publicKey(webcrypto, B), B, na, nb });
    assert.equal(r.number, v.number);
    // K cannot be read, neither by this page nor by another on the same address
    assert.equal(r.key.extractable, false);
    await assert.rejects(subtle.exportKey('raw', r.key));
    assert.equal(hex(await keyId(webcrypto, r.key)), v.id);
    assert.equal(hex(await proof(webcrypto, r.key, na, nb)), v.proof);
    await sending(r.key, na, nb, v);
  });
}

// The sending keys, which cannot be read either: what they make of 32 zero bytes
async function sending(key, na, nb, v) {
  const k = await sendingKeys(webcrypto, key, na, nb), zero = new Uint8Array(32);
  assert.equal(await raw(k.toWatch, zero, 'encrypt'), await raw(await aesKey(v.to_watch, 'encrypt'), zero, 'encrypt'));
  const sealed = un(await raw(await aesKey(v.to_client, 'encrypt'), zero, 'encrypt'));
  assert.equal(await raw(k.toClient, sealed, 'decrypt'), hex(zero));
  assert.deepEqual([k.toWatch.extractable, k.toClient.extractable], [false, false]);
}

for (const v of V.resume) {
  test(`a resumption: ${v.name}`, async () => {
    const key = await hmacKey(v.key), na = un(v.client_nonce), nb = un(v.watch_nonce);
    assert.equal(hex(await keyId(webcrypto, key)), v.id);
    assert.equal(hex(await proof(webcrypto, key, na, nb)), v.proof);
    await sending(key, na, nb, v);
  });
}

test('sealed, and in frames', async () => {
  for (const v of V.seal) {
    const s = await new Sealer(webcrypto, await aesKey(v.key, 'encrypt'), v.sequence - 1).seal(un(v.message));
    assert.equal(hex(s), v.sealed, v.name);
    assert.deepEqual(fragments(s, v.mtu, 2).map(hex), v.frames, v.name);
  }
});

test('taken, or not', async () => {
  for (const v of V.receive) {
    const o = new Opener(webcrypto, await aesKey(v.key, 'decrypt')), got = [];
    for (const s of v.sealed) {
      const m = await o.open(un(s));
      got.push(m && hex(m));
    }
    assert.deepEqual(got, v.taken, v.name);
    assert.equal(o.ends, v.ends, v.name);
  }
});

test('frames put together', () => {
  for (const v of V.frames) {
    const r = new Frames();
    assert.deepEqual(v.frames.map((f) => { const m = r.push(un(f)); return m && { category: m.category, bytes: hex(m.bytes) }; }), v.whole, v.name);
  }
});

test('keys that are not used', async () => {
  for (const v of V.keys_refused) assert.equal(await publicKey(webcrypto, un(v.public)), null, v.name);
  assert.ok(await publicKey(webcrypto, un(V.pair[0].watch_public)));
});

// ---- whole connections

// Web Crypto whose random is the vectors': a private key for a pairing, then the nonce
function given(random, pub) {
  const list = [...random];
  return {
    getRandomValues: (b) => { b.set(un(list.shift())); return b; },
    subtle: new Proxy(subtle, { get: (t, k) => (k !== 'generateKey' ? t[k].bind(t) : async () => {
      const publicBytes = un(pub());
      return { privateKey: await privateKey(list.shift(), publicBytes), publicKey: await subtle.importKey('raw', publicBytes, { name: 'ECDH', namedCurve: 'P-256' }, true, []) };
    }) }),
  };
}

// The place K is kept, in memory
const pocket = (kept = null) => ({
  kept, load() { return this.kept; }, save(key, id, seconds) { this.kept = { key, id, seconds }; }, drop() { this.kept = null; this.dropped = true; }, lasts() {}, ended() {},
});

// A link that plays the watch: what the client writes must be the frames of the next step; then the
// watch's frames of the steps after it come back
class Played {
  constructor(steps, mtu) {
    Object.assign(this, { steps: [...steps], mtu, connected: true, live: true, sent: [] });
  }

  async write(f) {
    this.sent.push(hex(f));
    const step = this.steps[0];
    assert.equal(step?.from, 'client');
    assert.equal(this.sent.at(-1), step.frames[this.sent.length - 1]);
    if (this.sent.length < step.frames.length) return;
    this.sent = [];
    this.steps.shift();
    this.play();
  }

  play() {
    while (this.steps.length && this.steps[0].from !== 'client') {
      const s = this.steps.shift();
      if (s.from) for (const x of s.frames) queueMicrotask(() => this.onNotify(un(x)));
      else this.user = s.user;
    }
  }

  disconnect() {
    this.connected = false;
    this.onDisconnect?.();
  }
}

for (const c of V.connections) {
  test(`a whole connection, the client's side: ${c.name}`, async () => {
    const link = new Played(c.steps, c.mtu), shown = [];
    const pub = () => c.steps.find((s) => s.message?.startsWith('9900')).message.slice(12, 142);
    const keys = pocket(c.key && { key: await hmacKey(c.key), id: await keyId(webcrypto, await hmacKey(c.key)) });
    const s = new Session(link, { crypto: given(c.client_random, pub), keys, onNumber: (n) => shown.push(n) });
    // The steps of the vectors: a message before trust, which the page never sends, is sent past the session
    const next = () => link.steps[0] && parseMessage(un(link.steps[0].message));
    if (!c.key) {
      // The page's own question before it, watches.js askDevice()
      await sendMessage(link, next().id, next().body.slice());
      await new Promise((r) => setTimeout(r, 5));
      await sendMessage(link, next().id, next().body.slice());
      await new Promise((r) => setTimeout(r, 5));
    }
    const refused = { 'refused': 'number-refused', 'nobody answers': 'number-nobody' }[c.name];
    if (refused) {
      await assert.rejects(s.pair(), { reason: refused });
      assert.equal(keys.kept, null);
      assert.equal(link.steps.length, 0);
      return;
    }
    const sealed = c.key ? await s.resume(keys.kept) : await s.pair();
    if (c.name.startsWith('a key the watch does not have')) {
      assert.equal(sealed, null);
      assert.ok(keys.dropped);
      assert.equal(link.steps.length, 0);
      return;
    }
    if (!c.key) assert.equal(keys.kept.seconds, 600);
    assert.equal(shown.length, c.key ? 0 : 1);
    const came = [];
    sealed.onNotify = (f) => came.push(hex(f.subarray(4)));
    const due = c.steps.slice(c.steps.length - link.steps.length).filter((x) => x.from === 'watch').map((x) => x.message);
    while (next()) {
      const n = came.length;
      await sendMessage(sealed, next().id, next().body.slice());
      while (came.length === n) await new Promise((r) => setTimeout(r, 1));
    }
    assert.deepEqual(came, due);
  });

  test(`a whole connection, the made-up watch's side: ${c.name}`, () => {
    const random = c.watch_random.map((x) => Buffer.from(x, 'hex')), clock = new Clock().realm();
    const t = new WatchTrust({ clock, user: () => 'by hand', random: () => random.shift() });
    if (c.key && c.name.startsWith('resumed')) t.key = Buffer.from(c.key, 'hex');
    const out = [], rx = new Frames();
    const s = new WatchSession(t, { send: (m, sealed) => out.push(...fragments(sealed ? s.seal(m) : m, c.mtu, sealed ? 2 : 1)), end() {} });
    // What the program answers, which is not the session's
    const program = (id) => un(c.steps.find((x) => x.from === 'watch' && !x.message.startsWith('8f0002008000') && parseMessage(un(x.message)).id === id + 1).message);
    for (const step of c.steps) {
      if (step.user) s.answered({ allows: 'allows', refuses: 'refuses', 'does nothing': 'nothing' }[step.user]);
      else if (step.from === 'client') {
        for (const f of step.frames) {
          const m = rx.push(un(f));
          if (!m) continue;
          const { id, body } = parseMessage(m.category === 2 ? s.open(m.bytes) : m.bytes);
          const own = m.category === 1 ? s.plain(id, body) : null;
          for (const a of own ?? (m.category === 2 || id === MSG.DEVICE_INFO ? [program(id)] : untrusted(id))) s.send(a, m.category === 2);
        }
      } else assert.deepEqual(out.splice(0).map(hex), step.frames, step.message.slice(0, 20));
    }
  });
}

// ---- what the client must stop at

const answers = (link, by) => {
  link.write = async (f) => {
    const { id } = parseMessage(f.slice(4));
    if (by[id]) queueMicrotask(() => { for (const x of fragments(message(id + 1, by[id]), link.mtu)) link.onNotify(x); });
  };
  return link;
};

for (const v of V.answers_refused.pair) {
  test(`nobody shown a number: ${v.name}`, async () => {
    // The client's public key is not in this vector: from the private one, as node does it
    const e = createECDH('prime256v1');
    e.setPrivateKey(Buffer.from(v.client_random[0], 'hex'));
    const link = answers(new Played([], 244), { [MSG.PAIR]: un(v.pair_reply), [MSG.PAIR_NONCE]: un(v.pair_number) });
    const shown = [], s = new Session(link, { crypto: given(v.client_random, () => hex(e.getPublicKey())), keys: pocket(), onNumber: (n) => shown.push(n) });
    await assert.rejects(s.open(), { reason: 'in-between' });
    assert.deepEqual([shown, link.connected], [[], false]);
  });
}

for (const v of V.answers_refused.resume) {
  test(`not the watch this key is for: ${v.name}`, async () => {
    const key = await hmacKey(v.key), keys = pocket({ key, id: await keyId(webcrypto, key) });
    const link = answers(new Played([], 244), { [MSG.RESUME]: un(v.resume_reply) });
    await assert.rejects(new Session(link, { crypto: given(v.client_random), keys }).open(), { reason: 'in-between', what: 'proof' });
    // K is kept: the watch it is for may be back
    assert.equal(keys.kept?.key, key);
    assert.equal(link.connected, false);
  });
}

// ---- the wait for a watch that cannot ask yet

// The tests' own time for what is run in t: a Clock whose timers are the global ones until t ends
function timeOf(t) {
  const clock = new Clock(), { now, setTimeout, clearTimeout } = clock.realm(), real = [globalThis.setTimeout, globalThis.clearTimeout, Date.now];
  t.after(() => { [globalThis.setTimeout, globalThis.clearTimeout, Date.now] = real; });
  [globalThis.setTimeout, globalThis.clearTimeout, Date.now] = [setTimeout, clearTimeout, now];
  return clock;
}

// A watch busy for 30 s each time it is asked, and a session with it that has come to the wait: busy() is
// called as it begins. pairs: how often the watch was asked; over: how open() ended, and when
async function waiting(clock, busy = () => {}) {
  const t0 = clock.t, link = answers(new Played([], 244), { [MSG.PAIR]: Uint8Array.of(4, 0, 1, 0, 30, 0) });
  const p = { link, pairs: 0, over: null, seconds: null }, { write } = link;
  link.write = async (f) => {
    if (!link.connected) throw new Error('GATT Server is disconnected');
    if (parseMessage(f.slice(4)).id === MSG.PAIR) p.pairs++;
    return write(f);
  };
  p.s = new Session(link, { crypto: webcrypto, keys: pocket(), onBusy: (seconds) => { p.seconds = seconds; busy(p); } });
  p.s.open().then(() => { p.over = ['open']; }, (e) => { p.over = [e.reason, clock.t - t0]; });
  // Web Crypto works outside the clock's time
  for (const end = performance.now() + 5000; !p.seconds && performance.now() < end;) await new Promise((r) => setImmediate(r));
  assert.equal(p.seconds, 30);
  return p;
}

for (const [name, reason, end] of [['cancelled', 'stopped', (p) => p.s.cancel()], ['the link lost', 'link-gone', (p) => p.link.disconnect()]]) {
  test(`waiting for a busy watch, ${name}: over at once, and the watch asked nothing more`, async (t) => {
    const clock = timeOf(t);
    // In the middle of it, and as it begins, from onBusy
    for (const at of [1000, 0]) {
      const p = await waiting(clock, at ? undefined : end);
      if (at) {
        await clock.pass(at);
        assert.equal(p.over, null);
        end(p);
      }
      await clock.pass(0);
      assert.deepEqual(p.over, [reason, at]);
      await clock.pass(60000);
      assert.equal(p.pairs, 1);
    }
  });
}

test('waiting for a busy watch, and something comes: not asked again before its time', async (t) => {
  const clock = timeOf(t), p = await waiting(clock);
  await clock.pass(1000);
  for (const f of fragments(message(MSG.PAIR_REPLY + 100), 244)) p.link.onNotify(f);
  await clock.pass(28000);
  assert.deepEqual([p.pairs, p.over], [1, null]);
  await clock.pass(2000);
  assert.equal(p.pairs, 2);
});
