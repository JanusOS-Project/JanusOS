// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The sender against the model of the watch: the answer to an image's last packet waited for
 * as long as the watch takes to write the image, not just the timeout; JBM stopping
 * the package at a safe point; the page giving up with a word to the watch, or without.
 */
import assert from 'node:assert/strict';

import { ERR, MSG, PACKET_DATA, PACKET_HEAD, put16 } from '../src/protocol.js';
import { ACK_RATE, DfuSender } from '../src/sender.js';
import { atBoth } from './both.mjs';
import { ModelLink } from './model.mjs';

const PACKET = PACKET_DATA + PACKET_HEAD;

// A package whose content no one checks: the model answers whatever comes
const pkg = (packets) => ({
  ctrl: new Uint8Array(16),
  images: [{ id: 0, body: new Uint8Array(packets * PACKET) }],
});

// The model, its answer to an image's last packet late by ms, as a watch still writing
function slowLink(ms) {
  const l = new ModelLink(244, {
    answers: {
      [MSG.IMAGE_PACKET]: (m, link) => {
        link.opts.answers = {};
        const a = link._answer(m);
        link.opts.answers = { [MSG.IMAGE_PACKET]: slow };
        if (a.length) setTimeout(() => { for (const x of a) link._notify(x); }, ms).unref();
        return [];
      },
    },
  });
  const slow = l.opts.answers[MSG.IMAGE_PACKET];
  return l;
}

atBoth('the last packet answered late, for a large image: still sent', async (link) => {
  // 40 packets, some 84 KB: ACK_RATE waits well past 200 ms for them
  const packets = 40;
  assert.ok((packets * PACKET) / ACK_RATE > 400);
  const s = new DfuSender(await link(slowLink(200)), { timeoutMs: 50 });
  await s.install(pkg(packets));
});

atBoth('what is waited for where the progress stops: the last packet\'s answer, the end', async (link) => {
  const waits = [];
  const s = new DfuSender(await link(new ModelLink(244)), { rspFreq: 4, onWait: (t) => waits.push(t) });
  await s.install(pkg(10));
  assert.deepEqual(waits, ['the watch takes the rest of it in', 'the watch checks the package']);
});

atBoth('a packet in the middle answered late: given up at the timeout', async (link) => {
  // Every 4th packet answered, the first answer late past the timeout but well within the wait
  // the last packet would get
  const s = new DfuSender(await link(slowLink(200)), { timeoutMs: 50, rspFreq: 4 });
  await assert.rejects(s.install(pkg(40)), /no answer/);
});

atBoth('the last packet not answered: given up', async (link) => {
  const s = new DfuSender(await link(slowLink(1000)), { timeoutMs: 50 });
  await assert.rejects(s.install(pkg(1)), /no answer/);
});

atBoth('an answer that comes twice: the second dropped, the package sent', async (link) => {
  const l = new ModelLink(244, {
    answers: {
      [MSG.FILE_INIT]: (m, link) => {
        link.opts.answers = {};
        const a = link._answer(m);
        return [...a, ...a];
      },
    },
  });
  const s = new DfuSender(await link(l), { timeoutMs: 200 });
  await s.install(pkg(2));
});

// The packets the model was sent, and whether it was told to give up
const sent = (l) => l.records.filter(([t, w]) => t === 1 && w[4] === MSG.IMAGE_PACKET).length;
const aborts = (l) => l.records.filter(([t, w]) => t === 1 && w[4] === MSG.ABORT).length;

atBoth('JBM, sent back to its menu, stops at the next packet: nothing more sent', async (link) => {
  const l = new ModelLink(244, {
    answers: {
      [MSG.IMAGE_PACKET]: () => {
        const body = new Uint8Array(2);
        put16(body, 0, ERR.USER_REJECT);
        return [{ id: MSG.IMAGE_PACKET_RSP, size: 2, code: ERR.USER_REJECT, body }];
      },
    },
  });
  const on = await link(l), e = await new DfuSender(on).install(pkg(10)).then(() => null, (x) => x);
  assert.equal(e.code, ERR.USER_REJECT);
  assert.match(e.message, /the watch stopped it/);
  // Refused out of turn: seen before the second packet goes, or the third where it has to be opened first
  assert.ok(sent(l) <= (on.sealed ? 2 : 1), sent(l));
  assert.equal(aborts(l), 0);
});

atBoth('given up by the page: ABORT before the next packet', async (link) => {
  const l = new ModelLink(244);
  const s = new DfuSender(await link(l));
  const write = l.write.bind(l);
  l.write = async (b) => {
    if (b[4] === MSG.IMAGE_PACKET && sent(l) === 2) s.abort();
    await write(b);
  };
  await assert.rejects(s.install(pkg(10)), /aborted/);
  assert.equal(sent(l), 3);
  assert.equal(aborts(l), 1);
});

atBoth('given up with something to go first: no packet after it, then ABORT', async (link) => {
  const l = new ModelLink(244);
  const s = new DfuSender(await link(l));
  const write = l.write.bind(l);
  const order = [];
  l.write = async (b) => {
    order.push(b[4]);
    if (b[4] === MSG.IMAGE_PACKET && sent(l) === 2) s.abort(async () => { order.push('before'); });
    await write(b);
  };
  await assert.rejects(s.install(pkg(10)), /aborted/);
  const at = order.indexOf('before');
  assert.ok(at > 0);
  assert.deepEqual(order.slice(at + 1), [MSG.ABORT]);
  assert.equal(aborts(l), 1);
});

atBoth('given up while an answer is waited for: ABORT at once', async (link) => {
  const l = new ModelLink(244);
  const s = new DfuSender(await link(l));
  const write = l.write.bind(l);
  // The last packet's answer waited for, which does not come before the abort
  l.write = async (b) => {
    await write(b);
    if (b[4] === MSG.IMAGE_PACKET && sent(l) === 10) setTimeout(() => s.abort(), 0);
  };
  l.opts.answers = { [MSG.IMAGE_PACKET]: () => [] };
  await assert.rejects(s.install(pkg(10)), /aborted/);
  assert.equal(sent(l), 10);
  assert.equal(aborts(l), 1);
});
