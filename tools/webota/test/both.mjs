// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A case at both kinds of watch: one without the gate, over the stand-in's link as it is, and one that
 * takes nothing without the session (src/session.js), the page allowed on it.
 */
import { webcrypto } from 'node:crypto';
import test from 'node:test';

import { fragments, parseMessage } from '../src/protocol.js';
import { Frames, Session } from '../src/session.js';
import { realClock } from './clock.mjs';
import { WatchSession, WatchTrust, untrusted } from './watch-session.mjs';

// The gate in front of a ModelLink, which has the messages in frames of its own as if there were none
class Gate {
  constructor(model) {
    this.model = model;
    this.mtu = model.mtu;
    this.connected = this.live = true;
    this.rx = new Frames();
    const out = new Frames();
    const send = (m, sealed) => {
      for (const f of sealed ? fragments(this.session.seal(m), this.mtu, 2) : fragments(m, this.mtu)) this.onNotify(f);
    };
    this.session = new WatchSession(new WatchTrust({ clock: realClock, userMs: 0 }), { send, end: () => this.disconnect() });
    model.onNotify = (f) => {
      const m = out.push(f);
      if (m) send(m.bytes, true);
    };
  }

  async write(frame) {
    const m = this.rx.push(frame);
    if (!m) return;
    if (m.category === 1) {
      const { id, body } = parseMessage(m.bytes);
      for (const a of this.session.plain(id, body) ?? untrusted(id)) this.session.send(a, false);
      return;
    }
    const open = this.session.open(m.bytes);
    if (open) for (const f of fragments(open, this.mtu)) await this.model.write(f);
  }

  disconnect() { this.onDisconnect?.(); }
}

const nowhere = { load: () => null, save() {}, drop() {}, lasts() {}, ended() {} };

// The link of a page that the watch behind model has allowed
export const sealed = (model) => new Session(new Gate(model), { crypto: webcrypto, keys: nowhere }).open();

// fn(link, come) at each: link(model) is what the page's side is given for a ModelLink, and come() waits
// for all that the watch has sent, which is opened a moment after it came where it is sealed
export function atBoth(name, fn) {
  test(name, () => fn(async (model) => model, async () => {}));
  test(`${name}, sealed`, () => {
    let on;
    return fn(async (model) => (on = await sealed(model)), () => on.rx);
  });
}
