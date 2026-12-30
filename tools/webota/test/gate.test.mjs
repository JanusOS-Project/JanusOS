// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The page at a watch that takes nothing without the link's session (src/session.js): what it does over it is
 * what it does over any link, the number is asked for once, and what the user or the watch says no to
 * is not tried again by itself.
 */
import assert from 'node:assert/strict';
import test from 'node:test';

import { WAYS, faults } from './cases.mjs';
import { Clock } from './clock.mjs';
import { Watch, radio } from './fakewatch.mjs';
import { Page, Storage } from './page.mjs';
import { Keeper } from '../src/keep.js';
import { MSG, fragments, message } from '../src/protocol.js';
import { PACKAGES, go } from './user.mjs';

const gated = (o, more = {}) => ({ ...o, watch: { ...o.watch, session: {}, ...more } });
const said = (r) => r.said.map((x) => x[1]);
const untrusted = (r) => r.log.filter((x) => /without trust/.test(x));

for (const [way, o] of Object.entries(WAYS)) {
  test(`${way}: the same messages, sealed, for one number`, async () => {
    const a = said(await go(o));
    // Without the session an update stops at JBM's menu for the user to go on: the page asks JBM for its command line
    // there, and not once the install is over
    if (way === 'update') a.splice(-2, 0, ...a.splice(a.indexOf(Buffer.from(message(MSG.SHELL_RUN)).toString('hex'), 3), 1));
    for (const [more, numbers] of [[{}, 1], [{ moves: true }, 1], [{ forgets: true }, way === 'update' ? 3 : 2]]) {
      const b = await go(gated(o, more));
      assert.ok(b.ok, b.log.join(' | '));
      assert.deepEqual(said(b), a, JSON.stringify(more));
      assert.equal(b.numbers.length, numbers, JSON.stringify(more));
      assert.deepEqual(untrusted(b), []);
    }
  });

  test(`${way}: whatever goes wrong, nothing without trust, and there in the end`, async () => {
    // Every fifth of them, some hundred a way; all of them with ALL=1, which takes minutes
    const step = process.env.ALL ? 1 : 5;
    for (const [from, more] of [[0, {}], [step >> 1, { moves: true }]]) {
      let not = 0, again = 0, cases = 0;
      const list = [...faults(way, await go(gated(o, more)))].filter(([name]) => /lost at|reload/.test(name));
      for (const [name, c] of list.filter((x, i) => i % step === from)) {
        const r = await go(gated(c, { ...more, faults: c.watch.faults }));
        cases++;
        assert.deepEqual(untrusted(r), [], name);
        // JBM's screen, lost with the page's question for it, is not sent again
        if (!r.ok) not++;
        // A second number only where the first was not answered, or its answer was lost
        if (r.numbers.length > 1) again++;
      }
      assert.ok(cases >= 10 && not <= cases / 10 && again <= Math.max(2, cases / 10), `${JSON.stringify(more)}: of ${cases}, ${not} not to the end, ${again} with a second number`);
    }
  });
}

// ---- one page at one watch, its user pressing by hand

async function load(p) {
  p.page = await Page.load({ clock: p.clock, bluetooth: radio(p.w).bluetooth, storage: p.storage, model: 'hk10promaxplus' });
  return p;
}

const at = (watch = {}) => {
  const clock = new Clock();
  const w = new Watch({ takenOver: true, installed: true, session: {}, ...watch, clock: clock.realm() });
  return load({ clock, w, storage: new Storage(), numbers: w.trust?.numbers, f() { return this.page.facts(); },
    until(fn, ms = 120000) { return clock.until(() => fn(this.f()), ms); } });
};

// The page loaded again, ms later
async function again(p, ms = 0) {
  p.page.leave();
  p.w.radio.dispose();
  await p.clock.pass(ms);
  return load(p);
}

const on = (f) => f.conn === 'on' && f.program && !f.task;
async function connected(p) {
  p.page.connect();
  assert.ok(await p.until(on), p.page.log().join('\n'));
}
const shown = (p) => !p.page.$('compare').hidden && `${p.page.$('number').firstElementChild.textContent} ${p.page.$('number').lastElementChild.textContent}`;

test('the number the page shows is the watch\'s, while it waits for the user', async () => {
  const p = await at({ session: { userMs: 5000 } });
  assert.equal(shown(p), false);
  p.page.connect();
  assert.ok(await p.until((f) => f.number));
  assert.equal(p.f().number, p.numbers[0]);
  assert.equal(shown(p), `${p.numbers[0].slice(0, 3)} ${p.numbers[0].slice(3)}`);
  assert.equal(p.f().conn, 'connecting');
  assert.ok(await p.until(on));
  assert.deepEqual([p.f().number, shown(p), p.f().sealed], [null, false, true]);
  assert.match(p.page.$('facts').innerHTML, /encrypted, this page allowed on the watch/);
});

for (const [user, text] of [['refuses', 'Not allowed on the watch. Press Connect to try again.'],
  ['nothing', 'Nobody answered on the watch. Press Connect to try again.']]) {
  test(`the user ${user === 'nothing' ? 'does ' : ''}${user}: said, and not asked again by itself`, async () => {
    const p = await at({ session: { user } });
    p.page.connect();
    assert.ok(await p.until((f) => f.hint));
    assert.deepEqual([p.f().hint, p.f().conn, shown(p)], [text, 'off', false]);
    assert.equal(p.page.$('nextText').textContent, text);
    await p.clock.pass(900000);
    assert.equal(p.numbers.length, 1);
    // Pressed again it is, with another number
    p.w.trust.user = 'allows';
    await connected(p);
    assert.equal(p.numbers.length, 2);
    assert.notEqual(p.numbers[0], p.numbers[1]);
  });
}

test('after a restart too: refused, or the link lost under the number, it is not asked for again', async () => {
  for (const user of ['refuses', 'by hand']) {
    const p = await at({ forgets: true });
    await connected(p);
    p.w.trust.user = user;
    p.page.run('reboot');
    assert.ok(await p.until((f) => f.number));
    if (user === 'by hand') p.w.lose();
    await p.clock.pass(110000);
    assert.deepEqual([p.f().conn, p.numbers.length, p.f().hint],
      ['off', 2, user === 'by hand' ? 'The link was lost. Press Connect to try again.' : 'Not allowed on the watch. Press Connect to try again.']);
  }
});

test('three times no: the watch asks no more for ten minutes, and the page says so', async () => {
  const p = await at({ session: { user: 'refuses' } });
  for (let i = 0; i < 3; i++) {
    p.page.connect();
    assert.ok(await p.until((f) => f.conn === 'off' && /^Not allowed/.test(f.hint)));
    await p.clock.pass(5000);
  }
  p.page.connect();
  assert.ok(await p.until((f) => /^The watch is busy/.test(f.hint)));
  const s = Number(/^The watch is busy\. Press Connect again in (\d+) s\.$/.exec(p.f().hint)[1]);
  assert.ok(s > 580 && s <= 600, p.f().hint);
  assert.equal(p.numbers.length, 3);
});

test('the watch busy for a moment is waited for, unless cancelled', async () => {
  for (const cancelled of [false, true]) {
    const p = await at();
    p.w.trust.askFrom = 12000;
    p.page.connect();
    assert.ok(await p.until((f) => f.busy));
    assert.deepEqual([p.page.$('nextTitle').textContent, p.page.$('nextText').textContent], ['The watch is busy', 'It can show a number in 12 s.']);
    if (cancelled) {
      p.page.disconnect();
      await p.clock.pass(100);
      assert.deepEqual([p.f().conn, p.f().busy, p.f().hint], ['off', 0, null]);
      await p.clock.pass(60000);
      assert.equal(p.numbers.length, 0);
      continue;
    }
    assert.ok(await p.until(on));
    assert.ok(p.clock.t > 12000 && p.clock.t < 20000, p.clock.t);
    assert.equal(p.numbers.length, 1);
  }
});

test('the page loaded again: known without a number for ten minutes, and then nobody is asked by itself', async () => {
  const p = await at();
  await connected(p);
  await again(p, 580000);
  assert.ok(await p.until(on));
  assert.equal(p.numbers.length, 1);
  await again(p, 610000);
  assert.ok(await p.until((f) => f.hint));
  assert.deepEqual([p.f().hint, p.f().conn, p.numbers.length],
    ['The watch does not know this page any more. Press Connect to compare a new number.', 'off', 1]);
  await connected(p);
  assert.equal(p.numbers.length, 2);
});

test('a connection of an hour does not use the key up', async () => {
  const p = await at();
  await connected(p);
  await p.clock.pass(3600000);
  await again(p, 60000);
  assert.ok(await p.until(on));
  assert.equal(p.numbers.length, 1);
});

test('disconnected by the user: the key is thrown away', async () => {
  const p = await at();
  await connected(p);
  assert.equal(p.storage.db.size, 1);
  p.page.disconnect();
  await p.clock.pass(1000);
  assert.deepEqual([p.f().conn, p.storage.db.size], ['off', 0]);
  await connected(p);
  assert.equal(p.numbers.length, 2);
});

test('cancelled while the number is compared, on the page as at its top', async () => {
  for (const id of ['numberCancel', 'connect']) {
    const p = await at({ session: { user: () => 'by hand' } });
    p.page.connect();
    assert.ok(await p.until((f) => f.number));
    assert.equal(p.page.$('connect').textContent, 'Cancel');
    p.page.press(id);
    await p.clock.pass(100);
    assert.deepEqual([p.f().conn, p.f().number, p.f().hint], ['off', null, null]);
    await p.clock.pass(300000);
    assert.equal(p.numbers.length, 1);
  }
});

test('the link lost under the number: said, and not asked again by itself', async () => {
  const p = await at({ session: { user: () => 'by hand' } });
  p.page.connect();
  assert.ok(await p.until((f) => f.number));
  p.w.lose();
  await p.clock.pass(120000);
  assert.deepEqual([p.f().conn, shown(p), p.f().hint, p.numbers.length], ['off', false, 'The link was lost. Press Connect to try again.', 1]);
});

test('a program from before the gate: plain, and said to be', async () => {
  const p = await at({ session: undefined });
  await connected(p);
  assert.equal(p.f().sealed, false);
  assert.match(p.page.$('facts').innerHTML, /not protected yet/);
  assert.equal(p.storage.db.size, 0);
});

test('eight sealed messages that do not hold end the connection, and the page comes back by itself', async () => {
  const p = await at({ broken: true });
  await connected(p);
  await p.page.pick('install', PACKAGES.install);
  p.page.run('install');
  assert.ok(await p.until((f) => f.view?.screen === 7));
  const links = p.w.links, { link } = p.w;
  for (let i = 0; i < 8; i++) link.onNotify(Uint8Array.from([2, 0, 28, 0, 255, 255, 0, 0, 0, 0, 0, 0, ...new Array(20).fill(i)]));
  assert.ok(await p.until((f) => on(f) && f.view && p.w.links > links));
  assert.equal(p.numbers.length, 1);
  assert.equal(p.f().ended.failed, true);
});

test('what comes plain is nobody\'s: not a yes, and not the watch\'s screen', async () => {
  const p = await at({ session: { user: () => 'by hand' } });
  // What somebody else on the air could send the page
  const inject = (m) => { for (const f of fragments(m, 244)) p.w.link.onNotify(f); };
  p.page.connect();
  assert.ok(await p.until((f) => f.number));
  inject(message(MSG.SESSION, Uint8Array.of(0, 0, 0x58, 2)));
  await p.clock.pass(1000);
  assert.equal(p.f().conn, 'connecting');
  p.w.link.session.answered('allows');
  assert.ok(await p.until((f) => on(f) && f.view));
  const seen = p.f().view;
  inject(message(MSG.VIEW, Object.assign(new Uint8Array(80), { 2: 2, 4: 0xff, 8: 14 })));
  await p.clock.pass(1000);
  assert.deepEqual(p.f().view, seen);
});

// ---- a watch whose JBM and JanusOS are at two addresses

const choosers = (p) => p.w.log.filter((x) => x === 'chooser').length;

test('two addresses: the user is asked to pick the other, once', async () => {
  const p = await at({ program: 'janus', moves: true });
  await connected(p);
  assert.equal(p.f().moves, true);
  await p.page.pick('update', PACKAGES.update);
  p.page.run('update');
  assert.ok(await p.until((f) => f.hint, 3000));
  assert.deepEqual([p.f().hint, p.f().pick, p.f().conn, p.f().task],
    ['The watch restarted into JBM, another Bluetooth device: press Connect and pick "Janus Boot Manager".', 'Janus Boot Manager', 'off', 'Updating JanusOS and /sys']);
  // Three minutes later is not too late, and there is no second number
  await p.clock.pass(180000);
  p.page.connect();
  assert.ok(await p.until((f) => f.program === 'janus' && on(f), 60000));
  assert.ok(p.w.log.includes('JanusOS in'));
  assert.deepEqual([p.numbers.length, choosers(p), p.f().ended], [1, 2, null]);
  // Known by now: the next time is as with one address
  p.w.log.length = 0;
  p.page.run('update');
  assert.ok(await p.until((f) => p.w.log.includes('JanusOS in') && f.program === 'janus' && on(f), 60000));
  assert.deepEqual([p.numbers.length, choosers(p)], [1, 0]);
});

test('two addresses: the link lost in the middle of a package, the same one is connected to again', async () => {
  const p = await at({ broken: true, moves: true });
  await connected(p);
  await p.page.pick('install', PACKAGES.install);
  p.page.run('install');
  assert.ok(await p.until((f) => f.view?.screen === 7));
  p.w.lose();
  assert.ok(await p.until((f) => f.conn === 'connecting', 1000));
  assert.ok(await p.until((f) => on(f) && f.view));
  assert.deepEqual([p.f().program, p.f().pick, choosers(p), p.numbers.length], ['jbm', undefined, 1, 1]);
});

test('two addresses: the link lost once the watch has all of a package, the other one is asked for', async () => {
  const p = await at({ broken: true, moves: true });
  await connected(p);
  await p.page.pick('install', PACKAGES.install);
  p.page.run('install');
  // Its answer to the package's end still on its way
  assert.ok(await p.until(() => p.w.log.includes('JanusOS in')));
  p.w.lose(200);
  assert.ok(await p.until((f) => f.pick, 1000));
  assert.equal(p.f().pick, 'JanusOS');
});

test('two addresses: picked as JanusOS again, the update says so', async () => {
  const p = await at({ program: 'janus', moves: true });
  await connected(p);
  await p.page.pick('update', PACKAGES.update);
  p.page.run('update');
  assert.ok(await p.until((f) => f.pick));
  p.w.restart('janus');
  await p.clock.pass(1000);
  p.page.connect();
  assert.ok(await p.until((f) => f.ended, 30000));
  assert.equal(p.f().ended.why, 'the watch came back as JanusOS');
});

test('from RAM: asked for at each start, whatever the browser knows, and the installed one stays known', async () => {
  for (const moves of [false, true]) {
    const p = await at({ installed: true, moves });
    await connected(p);
    await p.page.pick('ram', PACKAGES.ram);
    await p.page.pick('update', PACKAGES.update);
    const devices = [];
    for (let n = 1; n <= 2; n++) {
      p.page.run('ram');
      assert.ok(await p.until((f) => f.hint, 5000), p.page.log().join('\n'));
      assert.deepEqual([p.f().hint, p.f().pick, p.f().conn],
        ['The watch restarted into JanusOS, another Bluetooth device: press Connect and pick "JanusOS".', 'JanusOS', 'off']);
      await p.clock.pass(1000);
      p.page.connect();
      assert.ok(await p.until((f) => f.program === 'janus' && on(f), 5000), p.page.log().join('\n'));
      devices.push(p.w.picked.at(-1));
      assert.deepEqual([p.f().moves, /\+ram$/.test(p.f().version)], [true, true]);
      // Back in JBM, which is at its own address now
      p.page.run('update');
      assert.ok(await p.until((f) => f.pick === 'Janus Boot Manager', 5000), p.page.log().join('\n'));
      await p.clock.pass(1000);
      p.page.connect();
      assert.ok(await p.until((f) => f.pick === 'JanusOS' || (f.program === 'janus' && on(f)), 60000), p.page.log().join('\n'));
      if (p.f().pick) {
        // The JanusOS installed, for the first time from JBM's own address
        assert.equal(n, 1);
        await p.clock.pass(1000);
        p.page.connect();
        assert.ok(await p.until((f) => f.program === 'janus' && on(f), 5000), p.page.log().join('\n'));
      }
      assert.equal(p.f().version, 'JanusOS 0.9.0');
      p.w.restart('jbm');
      assert.ok(await p.until((f) => f.conn === 'off'));
      await p.clock.pass(1000);
      p.page.connect();
      assert.ok(await p.until((f) => f.program === 'jbm' && on(f), 5000));
    }
    assert.deepEqual(devices, ['fake-ram1', 'fake-ram2']);
    // One number for all of it: K went over each restart
    assert.equal(p.numbers.length, 1);
  }
});

test('from RAM: restarted, it is the installed JanusOS that is asked for', async () => {
  const p = await at({ installed: true });
  await connected(p);
  await p.page.pick('ram', PACKAGES.ram);
  p.page.run('ram');
  assert.ok(await p.until((f) => f.pick, 5000));
  await p.clock.pass(1000);
  await connected(p);
  p.page.run('restart');
  assert.ok(await p.until((f) => f.pick, 5000));
  assert.equal(p.f().pick, 'JanusOS');
  await p.clock.pass(1000);
  await connected(p);
  assert.deepEqual([p.f().version, p.w.picked.at(-1), p.numbers.length], ['JanusOS 0.9.0', 'fake-janus', 1]);
});

test('from RAM: the link lost in the middle of the package, JBM is connected to again', async () => {
  const p = await at();
  await connected(p);
  await p.page.pick('ram', PACKAGES.ram);
  p.page.run('ram');
  assert.ok(await p.until((f) => f.view?.screen === 7 || f.percent > 0, 5000));
  p.w.lose();
  assert.ok(await p.until((f) => f.conn === 'connecting', 1000));
  assert.ok(await p.until((f) => on(f) && f.view));
  assert.deepEqual([p.f().program, p.f().pick, choosers(p)], ['jbm', undefined, 1]);
});

// ---- the key

test('the key: as long as the watch keeps it, and no longer than ten minutes', async () => {
  const p = await at(), { clock } = p, store = { v: null, get: async () => store.v, set: async (v) => { store.v = v; }, delete: async () => { store.v = null; } };
  const later = () => new Keeper(store).load();
  const k = new Keeper(store);
  assert.equal(await k.load(), null);
  await k.save('K', 'id', 600);
  await clock.pass(599000);
  assert.deepEqual(await later(), { key: 'K', id: 'id' });
  await clock.pass(2000);
  assert.equal(await later(), null);
  assert.equal(store.v, null);
  // The watch keeps it for less, or says it does for more
  await k.save('K', 'id', 60);
  await clock.pass(61000);
  assert.equal(await later(), null);
  await k.save('K', 'id', 60000);
  await clock.pass(601000);
  assert.equal(await later(), null);
  // It does not grow old while a connection lasts, though nobody wrote down that it ended
  await k.save('K', 'id', 600);
  k.lasts();
  await clock.pass(3600000);
  assert.ok(await later());
  k.ended();
  await clock.pass(601000);
  assert.equal(await later(), null);
  // A clock put back
  await k.save('K', 'id', 600);
  store.v.seen += 5000;
  assert.equal(await later(), null);
});
