// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The web page of tests/e2e/, in node: janus-webota's library as its own page uses it, or the page
 * of tools/webota/ it was made from, through that repository's test/new-page.mjs and
 * tools/webota/test/page.mjs, in real time. navigator.bluetooth is what browser.py has a phone do;
 * the buttons are pressed by whoever is at the other end of the same socket (browser.py).
 *
 *   node page.mjs --webota DIR     DIR a checkout of janus-webota; the socket is file descriptor 3
 *
 * Both ways go frames: [length of the rest, 4 bytes][kind][...], numbers little-endian. Kind 0 is
 * JSON: a call { call, op, ... }, answered { re, value } or { re, error: { name, message } }, or
 * an event { event, ... }. Kind 1 is bytes the page writes, [call, 4 bytes][bytes], answered as a
 * call; kind 2 bytes notified, [link, 4 bytes][bytes]. The event "key" has a key of the link's
 * session, for the other end to tell the messages apart, with its use: 'encrypt' the page's.
 */
import { webcrypto } from 'node:crypto';
import { open, readFile } from 'node:fs/promises';
import { Socket } from 'node:net';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';

const { values: args } = parseArgs({ options: { webota: { type: 'string' } } });
const lib = (path) => import(pathToFileURL(`${args.webota}/${path}`).href);

// Before the original page's test puts its own in their place (tools/webota/test/page.mjs)
const real = { setTimeout, clearTimeout, now: performance.now.bind(performance), start: Date.now() };

// ---- time, with the interface of janus-webota's test/clock.mjs, and the host's

class RealClock {
  realm() {
    const timers = new Set();
    const realm = {
      now: () => real.start + real.now(),
      setTimeout: (fn, ms = 0, ...a) => {
        const t = real.setTimeout(() => { timers.delete(t); fn(...a); }, ms);
        timers.add(t);
        return t;
      },
      clearTimeout: (t) => {
        timers.delete(t);
        real.clearTimeout(t);
      },
      kill: () => {
        for (const t of timers) real.clearTimeout(t);
        realm.setTimeout = () => null;
      },
    };
    return realm;
  }

  hold(p) { return p; }
  async settle() { await this.pass(0); }
  pass(ms) { return new Promise((r) => { real.setTimeout(r, ms); }); }

  async until(cond, ms) {
    const end = real.now() + ms;
    while (!cond()) {
      if (real.now() > end) return false;
      await this.pass(5);
    }
    return true;
  }
}

// ---- the socket

class Port {
  constructor(socket, ops, onBytes) {
    this.socket = socket;
    this.last = 0;
    this.calls = new Map();
    let rest = Buffer.alloc(0);
    socket.on('data', (d) => {
      rest = rest.length ? Buffer.concat([rest, d]) : d;
      while (rest.length >= 4 && rest.length >= 4 + rest.readUInt32LE(0)) {
        const end = 4 + rest.readUInt32LE(0), frame = rest.subarray(4, end);
        rest = rest.subarray(end);
        if (frame[0] === 2) onBytes(frame.readUInt32LE(1), new Uint8Array(frame.subarray(5)));
        else this.take(JSON.parse(frame.subarray(1).toString()), ops);
      }
    });
    socket.on('close', () => process.exit(0));
  }

  frame(kind, ...parts) {
    const head = Buffer.alloc(5);
    head.writeUInt32LE(1 + parts.reduce((n, p) => n + p.length, 0));
    head[4] = kind;
    this.socket.write(Buffer.concat([head, ...parts]));
  }

  json(o) {
    // The flash's own bytes are not for the test to see over and over
    this.frame(0, Buffer.from(JSON.stringify(o, (_, v) => (v instanceof Uint8Array ? `${v.length} bytes` : v))));
  }

  async take(m, ops) {
    if (m.re !== undefined) {
      const { yes, no } = this.calls.get(m.re);
      this.calls.delete(m.re);
      if (m.error) no(Object.assign(new Error(m.error.message), { name: m.error.name }));
      else yes(m.value);
      return;
    }
    if (m.event) {
      ops[m.event](m);
      return;
    }
    try {
      this.json({ re: m.call, value: (await ops[m.op](m)) ?? null });
    } catch (e) {
      this.json({ re: m.call, error: { name: e.name, message: `${e.message}${e.reason ? ` ${JSON.stringify(e)}` : ''}\n${e.stack}` } });
    }
  }

  wait() {
    const call = ++this.last;
    return [call, new Promise((yes, no) => this.calls.set(call, { yes, no }))];
  }

  call(op, o = {}) {
    const [call, answer] = this.wait();
    this.json({ call, op, ...o });
    return answer;
  }

  write(bytes) {
    const [call, answer] = this.wait(), id = Buffer.alloc(4);
    id.writeUInt32LE(call);
    this.frame(1, id, bytes);
    return answer;
  }
}

// ---- navigator.bluetooth, of one page: a page loaded again has its own

class Radio {
  constructor() {
    this.devices = new Map();
    this.bluetooth = {
      requestDevice: async (o) => this.device(await port.call('requestDevice', { options: o })),
      getDevices: async () => (await port.call('getDevices')).map((d) => this.device(d)),
    };
  }

  device({ id, name }) {
    if (!this.devices.has(id)) this.devices.set(id, new Device(this, id));
    const d = this.devices.get(id);
    d.name = name;
    return d;
  }

  // The page gone: its link with it, and nothing more heard by it
  async dispose() {
    this.gone = true;
    await port.call('disconnect');
  }
}

class Device extends EventTarget {
  constructor(radio, id) {
    super();
    Object.assign(this, { radio, id, link: 0, open: new Set() });
    // Chrome has the same characteristic for every link to a device
    const ch = this.characteristic = Object.assign(new EventTarget(), {
      value: null,
      startNotifications: async () => { await this.during(port.call('startNotifications')); return ch; },
      stopNotifications: async () => { await this.during(port.call('stopNotifications')); return ch; },
      writeValueWithoutResponse: (b) =>
        this.during(port.write(new Uint8Array(b.buffer ?? b, b.byteOffset ?? 0, b.byteLength))),
    });
    this.gatt = {
      connected: false,
      device: this,
      connect: async () => {
        const c = await port.call('connect', { id });
        this.name = c.name;
        this.link = c.link;
        this.gatt.connected = true;
        return { getPrimaryService: async (uuid) => {
          await this.during(port.call('getPrimaryService', { uuid }));
          return { getCharacteristic: async (u) => {
            await this.during(port.call('getCharacteristic', { uuid: u }));
            return ch;
          } };
        } };
      },
      disconnect: () => {
        port.call('disconnect').catch(() => {});
        this.over();
      },
    };
  }

  // An operation on the link: it fails if the link goes before its end, even had it gone well
  // (Web Bluetooth's active algorithms)
  during(operation) {
    return new Promise((yes, no) => {
      this.open.add(no);
      operation.then(yes, no).finally(() => this.open.delete(no));
    });
  }

  over() {
    if (!this.gatt.connected) return;
    this.gatt.connected = false;
    for (const no of this.open) {
      no(new DOMException('GATT Server disconnected while performing a GATT operation.', 'NetworkError'));
    }
    if (!this.radio.gone) this.dispatchEvent(new Event('gattserverdisconnected'));
  }
}

let radio = null;

function notified(link, bytes) {
  for (const d of radio?.devices.values() ?? []) {
    if (d.link !== link || !d.gatt.connected || radio.gone) continue;
    d.characteristic.value = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    d.characteristic.dispatchEvent(new Event('characteristicvaluechanged'));
  }
}

// ---- the page

const { NewPage } = await lib('test/new-page.mjs');
const { Page: OriginalPage, Storage } = await import('../../tools/webota/test/page.mjs');
const { missing } = await lib('lib/rules.js');
const { WATCHES } = await lib('lib/watches.js');
const { IMG, PACKET_DATA, PACKET_HEAD, put32 } = await lib('lib/protocol.js');

const clock = new RealClock(), storage = new Storage();
let page = null, said = '';

/*
 * The library's own rules (rules.js missing()), but for the one of them no program for QEMU can
 * keep: that a program's first words are the watch's (package.js checkHcpu()). They are shown the
 * package with a watch's in their place, in a main program and in JBM's own update, which are those
 * they look at; what is sent is the package as it is
 */
function rules(action, facts, file, agreed) {
  const shown = file && { ...file, pkg: { ...file.pkg, images: file.pkg.images.map((i) => {
    if (![IMG.HCPU, IMG.JBM].includes(i.id)) return i;
    const body = i.body.slice(0, PACKET_HEAD + 8);
    put32(body, PACKET_HEAD, 0x20010000);
    put32(body, PACKET_HEAD + 4, 0x10000401);
    return { ...i, body };
  }) } };
  return missing(action, facts, shown, agreed);
}

const facts = () => {
  const f = page.facts();
  const { conn, name, program, model, version, takenOver, view, task, ended, hint, again, bad } = f;
  // Of the session, as the library has them; the page of tools/webota/ in its own way
  const trust = f.trust ?? (f.sealed ? 'sealed' : undefined);
  const number = typeof f.number === 'string' ? { digits: f.number } : f.number;
  return { conn, name, program, model, version, takenOver, view, task, ended, hint, again, bad, trust, number };
};

const tell = () => {
  if (!page) return;
  const f = JSON.stringify(facts());
  if (f !== said) port.json({ event: 'facts', facts: JSON.parse(said = f) });
};

// A backup's file, as a browser gives a page one to write to
async function sink(path) {
  const f = await open(path, 'w');
  return { write: async (b) => { await f.write(b); }, close: () => f.close(), abort: () => f.close() };
}

async function press({ action, path }) {
  switch (action) {
  case 'connect': return page.connect();
  case 'stop': return page.stop();
  case 'backup':
    if (!path) return page.run(action);
    if (page.installer.why('backup')) return false;
    page.installer.run('backup', { sink: await sink(path) });
    return true;
  // Where the page has no button: JBM's own menu, over the link
  case 'answer-restore-item': await page.installer.remote.answer(0x80, page.facts().view.screen); return true;
  case 'answer-restore': await page.installer.remote.answer(5, page.facts().view.screen); return true;
  // One the page of tools/webota/ has, and its stand-in for tests does not press
  case 'to-jbm': return page.press?.('toJbm') ?? page.run(action);
  default: return page.run(action);
  }
}

const ops = {
  // which: 'new' or 'original'; model, the watch picked; agreed and checked, what the user said and
  // the package's check; and for the watch's own rules, without the library's: strict false, those
  // on what has to be known, blind, that the watch is another than the one picked, force, all of
  // them: what is pressed is done, whatever the watch offers. There is a release for every watch
  load: async ({ which, model, agreed = true, checked = true, strict = true, blind = false, force = false }) => {
    radio = new Radio();
    const o = { clock, bluetooth: radio.bluetooth, storage, model };
    strict &&= !force;
    page = which === 'original' ? await OriginalPage.load(o) :
      await NewPage.load(o, { strict, agreed, checked, secure: true, released: WATCHES.map((w) => w.key) });
    if (which !== 'original' && strict) page.installer.check = rules;
    if (blind) {
      const i = page.installer, look = i.facts.bind(i);
      i.facts = () => { look(); i.f.bad = []; };
    }
    if (force) page.installer.why = () => null;
    said = '';
    tell();
  },
  /*
   * A package for a button. Of the library only: own, it is a file the user picked, not one of a
   * release; and what it finds in it changed after it has looked, for the watch's own checks:
   * damage, { image, packet }, one bit of that packet's first byte of an image, or of the control
   * packet with none
   */
  pick: async ({ action, path, own = false, damage }) => {
    await page.pick(action, new Uint8Array(await readFile(path)));
    if (own && page.installer) page.files[action].own = true;
    if (damage) {
      const file = page.files[action];
      const image = file.pkg.images.find((i) => i.id === damage.image);
      const [bytes, at] = image ? [image.body, damage.packet * (PACKET_DATA + PACKET_HEAD) + PACKET_HEAD] :
        [file.pkg.ctrl, file.pkg.ctrl.length >> 1];
      bytes[at] ^= 1;
    }
  },
  // What the press did to the facts is told ahead of its answer
  press: async (o) => {
    const pressed = await press(o);
    tell();
    return pressed;
  },
  why: ({ action }) => page.installer.why(action, page.files[action], page.agreed),
  // As a reload has it: the page goes, its timers and its link with it
  leave: async () => {
    page.leave();
    page = null;
    await radio.dispose();
  },
  disconnected: ({ link }) => {
    for (const d of radio?.devices.values() ?? []) if (d.link === link) d.over();
  },
};

const port = new Port(new Socket({ fd: 3 }), ops, notified);

// Told before the first message sealed with it is written
const { subtle } = webcrypto, importKey = subtle.importKey.bind(subtle);
subtle.importKey = (format, key, algorithm, extractable, uses) => {
  if (algorithm === 'AES-GCM') port.json({ event: 'key', use: uses[0], key: Buffer.from(key).toString('hex') });
  return importKey(format, key, algorithm, extractable, uses);
};

real.setTimeout(function look() {
  tell();
  real.setTimeout(look, 20);
}, 20);
port.json({ event: 'ready' });
