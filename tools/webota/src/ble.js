// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The link to the watch over Web Bluetooth: SiFli's serial transmission service, one
 * characteristic written without response and notifying back. The watch's own firmware has it; the
 * Janus Boot Manager is to have the same.
 */

export const UUID = {
  SERVICE: '00000000-0000-0000-6473-5f696c666973',
  DATA: '00000000-0000-0200-6473-5f696c666973',
};

/*
 * The watches the chooser lists: those advertising the service, and, as Chrome on Linux
 * matches no device on a service it advertises (BlueZ has it, the chooser stays empty), those
 * whose name is JBM's, JanusOS's or the watch's own firmware's
 */
export const FILTERS = [
  { services: [UUID.SERVICE] }, { namePrefix: 'Janus Boot Manager' }, { namePrefix: 'JanusOS' }, { namePrefix: 'HK10' },
];

// How long a connect to the watch picked before may take before it is picked again
export const RECONNECT_MS = 2500;

/*
 * How long the page tries to connect to a watch that restarts, before it begins again: longer than
 * BlueZ takes to give up by itself, 40 s, as it may begin only after 20. Cut short, the connection
 * comes up later all the same, and nobody's: the watch, which takes one, cannot be found then.
 */
export const CONNECT_MS = 45000;

export class BleLink {
  // The link each device is on now
  static current = new WeakMap();

  constructor(device, characteristic) {
    this.device = device;
    this.char = characteristic;
    // The device's link now: the characteristic may be the one of a link before, its
    // listeners still there, which are this link's alone from now on
    BleLink.current.set(device, this);
    // Chrome does not tell the MTU: taken as 247, which leaves 244 a write
    this.mtu = 244;
    this.onNotify = null;
    this.onDisconnect = null;
    characteristic.addEventListener('characteristicvaluechanged', (e) => {
      const v = e.target.value;
      if (this.onNotify && this.live) this.onNotify(new Uint8Array(v.buffer, v.byteOffset, v.byteLength));
    });
    device.addEventListener('gattserverdisconnected', () => this.live && this.onDisconnect?.());
  }

  get live() { return BleLink.current.get(this.device) === this; }

  /*
   * Ask the user for the watch and connect; reconnects to the same one if given it, or asks
   * again if that fails: BlueZ forgets a device it has not been paired with some 30 s after
   * the link went, and Chrome then has it "no longer in range" until it is picked again. The
   * chooser opens only within some 5 s of the click, so the reconnect is given up after
   * RECONNECT_MS.
   */
  static async connect(device, reconnectMs = RECONNECT_MS) {
    if (!navigator.bluetooth) throw new Error('this browser has no Web Bluetooth (Chrome or Edge, over https or localhost)');
    if (device) {
      let t;
      const late = new Promise((_, reject) => {
        t = setTimeout(() => reject(new Error('no answer')), reconnectMs);
      });
      try {
        return await Promise.race([BleLink._open(device), late]);
      } catch {
        // Picked again below; a connect still under way is dropped
        device.gatt.disconnect();
      } finally {
        clearTimeout(t);
      }
    }
    return BleLink._open(await BleLink.pick());
  }

  // The watch the user picks in the browser's chooser, not yet connected to
  static pick() {
    if (!navigator.bluetooth) throw new Error('this browser has no Web Bluetooth (Chrome or Edge, over https or localhost)');
    return navigator.bluetooth.requestDevice({ filters: FILTERS, optionalServices: [UUID.SERVICE] });
  }

  /*
   * Connected and its notifications on, or let go again. Connected again to the same device,
   * its notifications may be taken for on still, by Chrome or BlueZ, and not asked for again:
   * the watch, which forgets them with the link, or has restarted into another program, then
   * sends none (seen with JBM starting JanusOS). They are turned off first, so that
   * they are asked for anew.
   */
  static async _open(device) {
    // A connect begun after this one, to the same device, is not undone by this one failing
    const mine = {};
    BleLink.opening.set(device, mine);
    try {
      const server = await device.gatt.connect();
      const svc = await server.getPrimaryService(UUID.SERVICE);
      const ch = await svc.getCharacteristic(UUID.DATA);
      await ch.stopNotifications().catch(() => {});
      await ch.startNotifications();
      if (BleLink.opening.get(device) !== mine) throw new Error('another connect took over');
      return new BleLink(device, ch);
    } catch (e) {
      if (BleLink.opening.get(device) === mine) device.gatt.disconnect();
      throw e;
    }
  }

  // The latest connect begun to each device (_open())
  static opening = new WeakMap();

  get connected() { return this.device.gatt.connected; }

  async write(bytes) {
    if (this.char.writeValueWithoutResponse) await this.char.writeValueWithoutResponse(bytes);
    else await this.char.writeValue(bytes);
  }

  disconnect() {
    if (this.device.gatt.connected) this.device.gatt.disconnect();
  }
}
