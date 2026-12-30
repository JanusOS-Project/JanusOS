// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The link's connect against a stand-in Web Bluetooth: the chooser's filters, and a watch
 * connected to again, its notifications asked for anew, picked again when the browser no longer
 * has it in range.
 */
import assert from 'node:assert/strict';
import test from 'node:test';

import { BleLink, FILTERS, RECONNECT_MS, UUID } from '../src/ble.js';

/*
 * A device whose gatt.connect() fails while gone is set, and never answers while hangs is. Its
 * characteristic is the same object over links and keeps its notifications on, asking the watch for
 * them only when they were off, as was seen on Chrome with BlueZ; the watch, ccc, forgets them with
 * the link.
 */
function device(name) {
  const ch = {
    notifying: false,
    listeners: [],
    addEventListener(type, fn) { if (type === 'characteristicvaluechanged') ch.listeners.push(fn); },
    async startNotifications() { if (!ch.notifying) { ch.notifying = true; d.ccc = true; } },
    async stopNotifications() { if (ch.notifying) { ch.notifying = false; d.ccc = false; } },
  };
  const d = {
    name, gone: false, hangs: false, connects: 0, disconnects: 0, ccc: false,
    // The watch notifies bytes
    notify(bytes) {
      const value = new DataView(new Uint8Array(bytes).buffer);
      for (const fn of ch.listeners) fn({ target: { value } });
    },
    addEventListener() {},
    gatt: {
      connected: false,
      disconnect() { d.disconnects++; d.gatt.connected = false; },
      async connect() {
        d.connects++;
        if (d.hangs) return new Promise(() => {});
        if (d.gone) throw new Error('Bluetooth Device is no longer in range.');
        d.gatt.connected = true;
        d.ccc = false;
        return {
          async getPrimaryService(uuid) {
            assert.equal(uuid, UUID.SERVICE);
            return {
              async getCharacteristic(c) {
                assert.equal(c, UUID.DATA);
                return ch;
              },
            };
          },
        };
      },
    },
  };
  return d;
}

function bluetooth(picks) {
  const b = {
    asked: [],
    async requestDevice(opts) { b.asked.push(opts); return picks.shift(); },
  };
  Object.defineProperty(globalThis, 'navigator', { value: { bluetooth: b }, configurable: true });
  return b;
}

test('the chooser lists the watch by its service or its name', async () => {
  const bt = bluetooth([device('Janus Boot Manager')]);
  const l = await BleLink.connect();
  assert.equal(l.device.name, 'Janus Boot Manager');
  assert.equal(bt.asked.length, 1);
  assert.deepEqual(bt.asked[0].filters, FILTERS);
  assert.ok(bt.asked[0].filters.some((f) => f.namePrefix === 'Janus Boot Manager'));
  assert.ok(bt.asked[0].filters.some((f) => f.services?.includes(UUID.SERVICE)));
  assert.deepEqual(bt.asked[0].optionalServices, [UUID.SERVICE]);
});

test('connected to again without the chooser', async () => {
  const d = device('Janus Boot Manager');
  const bt = bluetooth([]);
  const l = await BleLink.connect(d);
  assert.equal(l.device, d);
  assert.equal(bt.asked.length, 0);
});

test('notifications asked for anew when connected to again', async () => {
  const d = device('Janus Boot Manager');
  bluetooth([]);
  await BleLink.connect(d);
  assert.equal(d.ccc, true);
  d.gatt.disconnect();
  await BleLink.connect(d);
  assert.equal(d.ccc, true);
});

test('what the watch sends goes to the link it is on, not to one before', async () => {
  const d = device('Janus Boot Manager');
  bluetooth([]);
  const old = await BleLink.connect(d);
  const got = { old: 0, now: 0 };
  old.onNotify = () => got.old++;
  d.gatt.disconnect();
  const now = await BleLink.connect(d);
  now.onNotify = () => got.now++;
  d.notify([1, 2, 3]);
  assert.deepEqual(got, { old: 0, now: 1 });
});

test('picked again when the browser lost it', async () => {
  const old = device('Janus Boot Manager'), again = device('Janus Boot Manager');
  old.gone = true;
  const bt = bluetooth([again]);
  const l = await BleLink.connect(old);
  assert.equal(old.connects, 1);
  assert.equal(bt.asked.length, 1);
  assert.equal(l.device, again);
});

test('picked again when the old one does not answer, within the click', async () => {
  const old = device('Janus Boot Manager'), again = device('Janus Boot Manager');
  old.hangs = true;
  const bt = bluetooth([again]);
  const t0 = Date.now();
  const l = await BleLink.connect(old, 50);
  assert.ok(Date.now() - t0 < 1000);
  assert.equal(old.disconnects, 1);
  assert.equal(l.device, again);
  assert.equal(bt.asked.length, 1);
  // Well inside the 5 s Chrome gives a click to open the chooser
  assert.ok(RECONNECT_MS <= 3000);
});
