// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The page at a watch whose JBM is from before 0.0.1: its slots at other places in the flash, which is a watch taken
 * over like any; its programs from before the session, JBM then updated before JanusOS goes through it; and at one
 * whose partition table no watch can have, to which nothing is written.
 */
import assert from 'node:assert/strict';
import test from 'node:test';

import { WAYS, faults } from './cases.mjs';
import { Clock } from './clock.mjs';
import { Watch, radio } from './fakewatch.mjs';
import { Page, Storage } from './page.mjs';
import { OLD_PLACES, TAKEN_OVER } from '../src/watches.js';
import { PACKAGES, go } from './user.mjs';

const TAKEN = Object.entries(WAYS).filter(([, o]) => o.watch.takenOver);
const watch = (o, more) => ({ ...o, watch: { ...o.watch, ...more } });

for (const [kind, gate] of [['', {}], [', sealed', { session: {} }]]) {
  test(`JBM's slots at the old places: the same messages as at the new ones${kind}`, async () => {
    assert.deepEqual(TAKEN.map(([way]) => way), ['update', 'repair', 'self-update', 'ram']);
    for (const [way, o] of TAKEN) {
      const [a, b] = [await go(watch(o, gate)), await go(watch(o, { ...gate, places: OLD_PLACES }))];
      assert.ok(a.ok && b.ok, `${way}: ${b.log.join(' | ')}`);
      assert.equal(b.facts.takenOver, true);
      assert.deepEqual(b.said, a.said, way);
    }
  });

  test(`a slot at each: nothing begun, by whichever button${kind}`, async () => {
    for (const places of [[TAKEN_OVER[0], OLD_PLACES[1]], [OLD_PLACES[0], TAKEN_OVER[1]]]) {
      for (const [way, o] of TAKEN) {
        const r = await go({ ...watch(o, { ...gate, places }), tries: 2 });
        // A program in RAM writes nothing of its own
        assert.equal(r.ok, way === 'ram', way);
        assert.deepEqual(r.begun.filter((x) => way !== 'ram'), [], way);
      }
    }
  });
}

// Both programs of the watch from before the session, as one that was taken over then
const BEFORE = { program: 'janus', takenOver: true, installed: true, session: {}, places: OLD_PLACES, before: ['jbm', 'janus'] };
const FIRST = { first: true };
const inOrder = (r) => r.log.filter((x) => /^J.* in$/.test(x));

test('programs from before the session: JBM updated first, and JanusOS through the new one', async () => {
  for (const more of [{}, { moves: true }, { places: TAKEN_OVER }, { program: 'jbm', broken: true }]) {
    const r = await go({ watch: { ...BEFORE, ...more }, goal: FIRST });
    assert.ok(r.ok, r.log.join(' | '));
    assert.deepEqual(inOrder(r), ['JBM in', 'JanusOS in'], JSON.stringify(more));
    assert.equal(r.numbers.length, 1);
    assert.ok(!r.log.some((x) => /without trust/.test(x)));
  }
  // JanusOS a new one already: it was allowed, and its old JBM hands no key on
  const r = await go({ watch: { ...BEFORE, before: ['jbm'] }, goal: FIRST });
  assert.deepEqual([r.ok, inOrder(r), r.numbers.length], [true, ['JBM in', 'JanusOS in'], 2]);
});

test('the same with something wrong at each message: there in the end, JBM always first', async () => {
  const way = { watch: BEFORE, goal: FIRST };
  // Every ninth of them; all of them with ALL=1
  const list = [...faults('before', await go(way), way)].filter((x, i) => process.env.ALL || i % 9 === 0);
  assert.ok(list.length > 30, list.length);
  let not = 0;
  for (const [name, c] of list) {
    const r = await go(c);
    if (!r.ok) not++;
    const [first] = inOrder(r);
    assert.ok(!first || first === 'JBM in', `${name}: ${r.log.join(' | ')}`);
  }
  assert.ok(not <= list.length / 10, `of ${list.length}, ${not} not to the end`);
});

// ---- the page's own words, its user pressing by hand

async function at(more = {}) {
  const clock = new Clock(), w = new Watch({ ...BEFORE, ...more, clock: clock.realm() });
  const page = await Page.load({ clock, bluetooth: radio(w).bluetooth, storage: new Storage(), model: 'hk10promaxplus' });
  for (const a of ['install', 'update', 'self-update']) await page.pick(a, PACKAGES[a]);
  const p = { w, page, f: () => page.facts(), until: (fn, ms = 120000) => clock.until(() => fn(page.facts()), ms), pass: (ms) => clock.pass(ms) };
  page.connect();
  assert.ok(await p.until(on), page.log().join('\n'));
  return p;
}
const on = (f) => f.conn === 'on' && f.program && !f.task && (f.program !== 'jbm' || f.view);

test('an update from JanusOS stops at the menu of a JBM from before the session, and says what is next', async () => {
  for (const before of [['jbm', 'janus'], ['jbm']]) {
    const p = await at({ before });
    assert.ok(p.page.run('update'));
    assert.ok(await p.until((f) => f.ended));
    assert.deepEqual([p.f().ended.failed, p.f().program, p.f().sealed, p.w.begun], [true, 'jbm', false, []]);
    assert.match(p.page.$('nextText').textContent, /^JBM is to be updated first\. .*Update it/);
    assert.equal(p.page.$('nextActs').children[0].textContent, 'Update JBM');
    p.page.leave();
  }
});

test('installed through it only once the user has said that it is meant', async () => {
  const p = await at({ program: 'jbm' });
  assert.ok(p.page.press('janusSend'));
  assert.equal(p.page.$('sure').hidden, false);
  await p.pass(5000);
  assert.deepEqual([p.f().task ?? null, p.w.begun], [null, []]);
  p.page.$('sureYes').onclick();
  assert.ok(await p.until(() => p.w.log.includes('JanusOS in')));
  // Taken over: no question about a backup
  assert.equal(p.page.$('ask').hidden, true);
  p.page.leave();
  // Of the new one it is no question
  const n = await at({ program: 'jbm', before: ['janus'] });
  assert.ok(n.page.press('janusSend'));
  assert.equal(n.page.$('sure').hidden, true);
  assert.ok(await n.until(() => n.w.log.includes('JanusOS in')));
  n.page.leave();
});

test('a partition table there cannot be: said on the overview, and each button closed with why', async () => {
  const p = await at({ program: 'jbm', before: [], places: [TAKEN_OVER[0], OLD_PLACES[1]] });
  assert.equal(p.f().strange, true);
  assert.equal(p.page.$('nextTitle').textContent, 'A partition table nobody knows');
  assert.match(p.page.$('facts').innerHTML, /<dt>Taken over<\/dt><dd><span class="err">the partition table is neither/);
  assert.equal(p.page.$('firstNote').hidden, true);
  for (const id of ['janusSend', 'selfSend', 'restore']) assert.equal(p.page.press(id), false, id);
  for (const id of ['janusWhy', 'selfWhy', 'restoreWhy']) assert.match(p.page.$(id).textContent, /nothing is written to it$/, id);
  assert.equal(p.page.$('backupWhole').disabled, false);
  p.page.leave();
  // A JanusOS from before the session does not say which it is: JBM does, before anything is sent
  const janus = await at({ before: ['janus'], places: [TAKEN_OVER[0], OLD_PLACES[1]] });
  assert.equal(janus.f().strange, false);
  assert.ok(janus.page.run('update'));
  assert.ok(await janus.until((f) => f.ended));
  assert.deepEqual([janus.f().program, janus.w.begun], ['jbm', []]);
  assert.match(janus.f().ended.why, /nothing is written to it$/);
  janus.page.leave();
  // Any table may be that of a watch the page does not know
  const other = await at({ program: 'jbm', model: 'unknown', before: [], places: [TAKEN_OVER[0], OLD_PLACES[1]] });
  assert.equal(other.f().strange, false);
  other.page.leave();
});
