// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The page at watches whose programs are not each other's, the Pro Max+ and the ULTRA3: everything done on
 * an ULTRA3 as on the other; a package for one never begun on the other, whichever was picked and whichever
 * program answers; and a watch whose JBM is not its own, one for the other or from before the ULTRA3.
 */
import assert from 'node:assert/strict';
import test from 'node:test';

import { WAYS } from './cases.mjs';
import { Clock } from './clock.mjs';
import { Watch, radio } from './fakewatch.mjs';
import { Page, Storage } from './page.mjs';
import { PACKAGES, go, packagesFor } from './user.mjs';

const PLUS = 'hk10promaxplus', ULTRA3 = 'hk10ultra3';
const NAME = { [PLUS]: 'HK10 Pro Max+', [ULTRA3]: 'HK10 ULTRA3' };
const OF = { [PLUS]: PACKAGES, [ULTRA3]: await packagesFor(ULTRA3) };
const UNSAID = await packagesFor('');
const on = (way, model, more) => ({ ...WAYS[way], ...more, watch: { ...WAYS[way].watch, model, ...more?.watch } });

test('an ULTRA3: every way to its end, with its own packages', async () => {
  for (const way of Object.keys(WAYS)) {
    const r = await go(on(way, ULTRA3, { model: ULTRA3, packages: OF[ULTRA3] }));
    assert.ok(r.ok, `${way}: ${r.log.join(' | ')}`);
    assert.equal(r.facts.bad, false, way);
    if (way !== 'ram') assert.equal(r.facts.takenOver, true, way);
  }
});

test('a package for the one is not begun on the other, whichever was picked', async () => {
  for (const [is, other] of [[PLUS, ULTRA3], [ULTRA3, PLUS]]) {
    for (const picked of [is, other, 'unsupported']) {
      for (const packages of [OF[other], UNSAID]) {
        for (const way of ['stock', 'takeover', 'update', 'self-update', 'ram']) {
          const r = await go(on(way, is, { model: picked, packages, tries: 1, minutes: 2 }));
          assert.equal(r.ok, false, `${way} on ${is}, picked ${picked}`);
          assert.deepEqual(r.begun, [], `${way} on ${is}, picked ${picked}`);
        }
      }
    }
  }
});

async function at(o, picked = ULTRA3) {
  const clock = new Clock(), w = new Watch({ program: 'jbm', model: ULTRA3, ...o, clock: clock.realm() });
  const page = await Page.load({ clock, bluetooth: radio(w).bluetooth, storage: new Storage(), model: picked });
  page.connect();
  assert.ok(await clock.until(() => up(page.facts()), 120000), page.log().join('\n'));
  return { w, page, until: (fn) => clock.until(() => fn(page.facts()), 120000) };
}
const up = (f) => f.conn === 'on' && f.program && !f.task && (f.program !== 'jbm' || f.view);

// The JBM of each watch on the other, and one from before the ULTRA3, in JBM's own words
const STRANGERS = [
  [ULTRA3, { knows: false }, 'HK10 ULTRA3', 'HK10 ULTRA3 (5657) is not a watch JBM knows.'],
  [ULTRA3, { another: true }, 'HK10 ULTRA3', 'HK10 ULTRA3 needs a boot manager of its own.'],
  [PLUS, { another: true }, 'HK10 PRO MAX+', 'HK10 PRO MAX+ needs a boot manager of its own.'],
];

test('a JBM that is not the watch\'s: said so, and what it does on any watch still done', async () => {
  for (const [is, o, own, says, picked] of STRANGERS.flatMap((s) => [[...s, s[0]], [...s, 'unsupported']])) {
    const other = is === PLUS ? ULTRA3 : PLUS;
    const { page, w, until } = await at({ model: is, ...o }, picked);
    assert.deepEqual([page.facts().model, page.facts().bad, page.facts().vendor.name], ['unknown', [], own]);
    assert.equal(page.$('nextTitle').textContent, 'Back up, or put the stock firmware back');
    assert.equal(page.$('nextText').textContent, `${says} JBM installs nothing on this watch.`);
    assert.match(page.$('facts').innerHTML, /<span class="warn">unknown, as JBM takes it<\/span>/);
    if (picked === is) assert.match(page.$('checks').innerHTML, /may not be the JBM for the .*: then put the stock firmware back/);
    for (const a of ['install', 'self-update', 'ram']) await page.pick(a, OF[is][a]);
    for (const [id, why] of [['janusSend', 'janusWhy'], ['selfSend', 'selfWhy']]) {
      assert.equal(page.press(id), false, id);
      assert.match(page.$(why).textContent, /^This JBM does not know the watch/);
    }
    // A backup, the stock firmware put back, a program from RAM for this watch and for no other
    for (const id of ['backupWhole', 'restore']) assert.equal(page.$(id).disabled, false, id);
    await page.pick('ram', OF[other].ram);
    assert.equal(page.press('ramSend'), false);
    assert.equal(page.$('ramWhy').textContent, `This package is for another watch, the ${NAME[other]}`);
    await page.pick('ram', OF[is].ram);
    assert.ok(page.run('ram'), page.$('ramWhy').textContent);
    assert.ok(await until(() => w.log.includes('RAM in')));
    page.leave();
  }
});

test('the same one with another watch picked: nothing written, and said which it is', async () => {
  const { page } = await at({ knows: false }, PLUS);
  assert.deepEqual(page.facts().bad, ["the watch's own firmware is the HK10 ULTRA3's"]);
  assert.equal(page.$('nextTitle').textContent, 'Not the watch picked');
  assert.equal(page.$('restore').disabled, true);
  page.leave();
});

test('a JanusOS of another watch in RAM: what JBM says counts once it is asked', async () => {
  // Nothing was picked that could be checked, and JanusOS says what it was built for
  const { page, w, until } = await at({ program: 'janus', janusFor: PLUS, takenOver: true, installed: true, session: {} }, 'unsupported');
  await page.pick('update', OF[PLUS].update);
  assert.ok(page.run('update'));
  assert.ok(await until((f) => f.ended));
  assert.deepEqual([page.facts().program, page.facts().ended.failed, w.begun], ['jbm', true, []]);
  assert.match(page.facts().ended.why, /for another watch, the HK10 Pro Max\+/);
  page.leave();
});

test('the page names the stock firmware of the watch picked', async () => {
  for (const [picked, name] of [[ULTRA3, '"HK10 ULTRA3"'], [PLUS, '"HK10 PRO MAX+"'], ['unsupported', "the watch's own name"]]) {
    const clock = new Clock(), w = new Watch({ clock: clock.realm() });
    const page = await Page.load({ clock, bluetooth: radio(w).bluetooth, storage: new Storage(), model: picked });
    assert.ok(page.$('nextText').textContent.includes(`The stock firmware shows as ${name},`), page.$('nextText').textContent);
    page.leave();
  }
});
