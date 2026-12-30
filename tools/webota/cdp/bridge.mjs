// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * navigator.bluetooth of a page in Chrome, whose devices are the made-up watch's in node, for pagetest.mjs:
 * what the page asks goes over a binding of the DevTools protocol to test/fakewatch.mjs's own, and what
 * comes of it back. The watch stays in node for the cryptography of its side, which is node's own
 * (test/watch-session.mjs).
 */
import { radio } from '../test/fakewatch.mjs';

// In the page, before any script of its own
function inside() {
  const waits = new Map(), devices = new Map();
  let count = 0;
  const ask = (what, o = {}) => new Promise((yes, no) => {
    const id = ++count;
    waits.set(id, { yes, no });
    window.toWatch(JSON.stringify({ id, what, ...o }));
  });
  const bytes = (s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
  class Device extends EventTarget {
    constructor({ id, name }) {
      super();
      this.id = id;
      this.name = name;
      const device = this, ch = new EventTarget();
      ch.startNotifications = ch.stopNotifications = async () => ch;
      ch.writeValueWithoutResponse = (b) => ask('write', { device: id, data: btoa(String.fromCharCode(...new Uint8Array(b.buffer ?? b, b.byteOffset ?? 0, b.byteLength))) });
      this.ch = ch;
      const server = { getPrimaryService: async () => ({ getCharacteristic: async () => ch }) };
      this.gatt = { connected: false, disconnect() { ask('disconnect', { device: id }).catch(() => {}); if (this.connected) device.gone(); },
        connect: async () => { await ask('connect', { device: id }); this.gatt.connected = true; return server; } };
    }

    gone() {
      this.gatt.connected = false;
      this.dispatchEvent(new Event('gattserverdisconnected'));
    }
  }
  const known = (d) => {
    if (!devices.has(d.id)) devices.set(d.id, new Device(d));
    devices.get(d.id).name = d.name;
    return devices.get(d.id);
  };
  const one = (m) => {
    const w = waits.get(m.id), d = devices.get(m.device);
    waits.delete(m.id);
    if (w) return m.error ? w.no(Object.assign(new Error(m.error), { name: m.name })) : w.yes(m.value);
    if (m.what === 'gone' && d?.gatt.connected) d.gone();
    if (m.what === 'data' && d) {
      d.ch.value = new DataView(bytes(m.data).buffer);
      d.ch.dispatchEvent(new Event('characteristicvaluechanged'));
    }
  };
  window.fromWatch = (list) => list.forEach(one);
  Object.defineProperty(navigator, 'bluetooth', { configurable: true, value: {
    requestDevice: async (o) => {
      // As Chrome's own: only within a press, and with a filter that lets the watch through
      if (!navigator.userActivation.isActive) throw Object.assign(new Error('Must be handling a user gesture'), { name: 'SecurityError' });
      return known(await ask('request', { filters: o.filters }));
    },
    getDevices: async () => (await ask('devices')).map(known),
  } });
}

const NONE = Object.assign(new Error('User cancelled the requestDevice() chooser.'), { name: 'NotFoundError' });

/**
 * @param p      the page, cdp.mjs openPage()
 * @param watch  () => the Watch there is now; asked at each load of the page
 * @return { reload(), called before the page is loaded: its links go }
 */
export async function bridge(p, watch) {
  const b = { r: null };
  // All the frames of a message in one
  let list = [];
  const tell = (m) => {
    if (list.push(m) > 1) return;
    setImmediate(() => p.evaluate(`window.fromWatch?.(${JSON.stringify(list.splice(0))})`).catch(() => {}));
  };
  const dev = (id) => Object.values(b.r.devices).find((d) => d.id === id);
  b.reload = () => {
    b.r?.dispose();
    const r = b.r = radio(watch());
    for (const d of Object.values(r.devices)) {
      d.addEventListener('gattserverdisconnected', () => b.r === r && tell({ what: 'gone', device: d.id }));
      d.ch.addEventListener('characteristicvaluechanged', () => b.r === r && tell({ what: 'data', device: d.id, data: Buffer.from(d.ch.value.buffer, d.ch.value.byteOffset, d.ch.value.byteLength).toString('base64') }));
    }
  };
  const did = {
    request: async ({ filters }) => {
      const d = await b.r.bluetooth.requestDevice();
      if (!filters.some((f) => f.services || (f.namePrefix && d.name.startsWith(f.namePrefix)))) throw NONE;
      return { id: d.id, name: d.name };
    },
    devices: async () => (await b.r.bluetooth.getDevices()).map((d) => ({ id: d.id, name: d.name })),
    connect: ({ device }) => dev(device).gatt.connect().then(() => null),
    disconnect: async ({ device }) => dev(device).gatt.disconnect(),
    write: ({ device, data }) => dev(device).ch.writeValueWithoutResponse(new Uint8Array(Buffer.from(data, 'base64'))),
  };
  p.on(async (method, m) => {
    if (method !== 'Runtime.bindingCalled' || m.name !== 'toWatch') return;
    const { id, what, ...o } = JSON.parse(m.payload);
    try {
      tell({ id, value: await did[what](o) ?? null });
    } catch (e) {
      tell({ id, error: e.message, name: e.name });
    }
  });
  await p.send('Runtime.addBinding', { name: 'toWatch' });
  await p.send('Page.addScriptToEvaluateOnNewDocument', { source: `(${inside})()` });
  return b;
}
