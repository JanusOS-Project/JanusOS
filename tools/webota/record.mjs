#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Make the recordings tests/dfu plays to dfu, by running this page's own sender and
 * backup receiver against test/model.mjs, which answers as the watch should:
 *
 *   record.mjs [--keys DIR] [-o tests/dfu/rec] [--sys sys.img]
 *
 * The keys are SiFli's sifli02 (see mkpkg.mjs); the recordings are committed, so the tests
 * need neither node nor the keys. Each scenario is a file of the same name. The test /sys sent
 * in pages is tests/dfu/rec/sys.form, its form, which --sys makes anew from an image
 * (tests/scripts/sys_sparse.py make).
 *
 *   record.mjs --package janus.zip -o janus.rec
 *
 * records the sending of one package as it is given out, for JBM on QEMU to be sent it
 * (tools/release/install.py). It needs no keys: the package has its signatures.
 */
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { parseArgs } from 'node:util';

import { BackupReceiver } from './src/backup.js';
import { makePackage, readPackage, sparse } from './src/package.js';
import { Endpoint, MSG, ERR, IMG, PACKET_HEAD, message, put16, put32, u16 } from './src/protocol.js';
import { LogFollower, NEW } from './src/log.js';
import { ANSWER, Remote, SCREEN } from './src/remote.js';
import { runCommand } from './src/shell.js';
import { DfuSender } from './src/sender.js';
import { askDevice } from './src/watches.js';
import { ModelLink, deviceInfoMessage, pattern } from './test/model.mjs';
import { keyDir, loadKeys } from './mkpkg.mjs';

// The test images, as tests/dfu/main.c makes them too: 3 packets and 2
export const HCPU_LEN = 5000;
export const RES_LEN = 3000;
export const testImages = () => [
  { id: IMG.HCPU, data: pattern(HCPU_LEN, 1) },
  { id: IMG.RES, data: pattern(RES_LEN, 2) },
];

export async function testPackage(keys, spoil = {}, images = testImages()) {
  const f = await makePackage(images, keys, undefined, spoil);
  const body = {
    [IMG.HCPU]: f['ota/outapp.bin'], [IMG.RES]: f['ota/res.bin'],
    [IMG.JBM]: f['ota/jbm.bin'], [IMG.RAM]: f['ota/ram.bin'],
    [IMG.SYS_SPARSE]: f['ota/sys.bin'],
  };
  return { ctrl: f['ota/ctrl_packet.bin'], images: images.map((i) => ({ id: i.id, body: body[i.id] })) };
}

// Run fn, which is expected to fail as the watch's answers say; anything else is a mistake here
async function failing(fn, what) {
  try {
    await fn();
  } catch (e) {
    return;
  }
  throw new Error(`${what}: the sender did not fail`);
}

// Have send() change or lose the n-th message of id once: fn(body) gives the body, or null
function tamper(sender, id, n, fn) {
  let seen = 0;
  sender.send = async (mid, body) => {
    if (mid === id && ++seen === n) {
      body = fn(body.slice());
      if (!body) return;
    }
    await Endpoint.prototype.send.call(sender, mid, body);
  };
}

// The test /sys in pages, as committed
export const SYS_FORM = new URL('../../tests/dfu/rec/sys.form', import.meta.url).pathname;

export async function scenarios(keys, sysForm = new Uint8Array(readFileSync(SYS_FORM))) {
  const pkg = await testPackage(keys);
  const out = {};
  const run = async (name, mtu, opts, fn) => {
    const link = new ModelLink(mtu, opts);
    await fn(link);
    out[name] = link.recording();
  };

  // As webota sends: an answer only after each image's last packet
  await run('good', 244, {}, (l) => new DfuSender(l).install(pkg));
  // The smallest link, both ways in fragments, and every packet answered
  await run('good-mtu20', 20, {}, (l) => new DfuSender(l, { rspFreq: 1 }).install(pkg));
  // JanusOS without its /sys, as JBM that starts it from RAM takes it
  const codeOnly = await testPackage(keys, {}, testImages().slice(0, 1));
  await run('code-only', 244, {}, (l) => new DfuSender(l).install(codeOnly));
  // JanusOS and the test /sys in pages (tests/scripts/sys_sparse.py)
  const sys = await testPackage(keys, {}, [testImages()[0], { id: IMG.SYS_SPARSE, data: sysForm }]);
  await run('sys-sparse', 244, {}, (l) => new DfuSender(l).install(sys));
  // JBM's own update, the main program's pattern under its own id
  const jbm = await testPackage(keys, {}, [{ id: IMG.JBM, data: pattern(HCPU_LEN, 1) }]);
  await run('jbm', 244, {}, (l) => new DfuSender(l).install(jbm));
  // A program to load into RAM, the same under its own id
  const ram = await testPackage(keys, {}, [{ id: IMG.RAM, data: pattern(HCPU_LEN, 1) }]);
  await run('ram', 244, {}, (l) => new DfuSender(l).install(ram));
  // A sender of protocol version 102, which numbers packets in 4 bytes
  await run('good-v2', 244, { version: 102 }, (l) =>
    new DfuSender(l, { version: 102, rspFreq: 2 }).install(pkg));

  // The link goes after the first packet; the sender starts over and gets it all across
  await run('restart', 244, {}, async (l) => {
    const s = new DfuSender(l);
    tamper(s, MSG.IMAGE_PACKET, 2, () => { throw new Error('cut'); });
    await failing(() => s.install(pkg), 'restart');
    l.disconnect();
    await new DfuSender(l).install(pkg);
  });

  // The link goes after the second packet, half of the package in, and does not come back:
  // JBM's install ends there, back at its menu; then the same of its own update
  await run('lost', 244, {}, async (l) => {
    const s = new DfuSender(l);
    tamper(s, MSG.IMAGE_PACKET, 3, () => { throw new Error('cut'); });
    await failing(() => s.install(pkg), 'lost');
    l.disconnect();
  });
  await run('jbm-lost', 244, {}, async (l) => {
    const s = new DfuSender(l);
    tamper(s, MSG.IMAGE_PACKET, 3, () => { throw new Error('cut'); });
    await failing(() => s.install(jbm), 'jbm-lost');
    l.disconnect();
  });
  // The same half of the package, the link kept up: the web page gone quiet
  // (dfu_replay_held(), and JBM's Stop that gives up once nothing more comes)
  await run('stall', 244, {}, async (l) => {
    const s = new DfuSender(l);
    tamper(s, MSG.IMAGE_PACKET, 3, () => { throw new Error('cut'); });
    await failing(() => s.install(pkg), 'stall');
  });

  // The control packet damaged in its encrypted part: refused, SiFli's code 9
  await run('bad-ctrl', 244, { answers: { [MSG.INIT_EXT]: ERR.CONTROL_INVALID } }, async (l) => {
    const s = new DfuSender(l);
    tamper(s, MSG.INIT_EXT, 1, (b) => { b[40] ^= 0x10; return b; });
    await failing(() => s.install(pkg), 'bad-ctrl');
  });

  // The control packet whole, but its signature is of something else: refused as well
  const badSig = await testPackage(keys, { signedContent: (c) => { c[1] ^= 1; return c; } });
  await run('bad-sig', 244, { answers: { [MSG.INIT_EXT]: ERR.CONTROL_INVALID } }, async (l) => {
    await failing(() => new DfuSender(l).install(badSig), 'bad-sig');
  });

  // The main program arrives whole, but is not the one its signature is of: code 8 at its end
  const wrong = await testPackage(keys, {
    signedImage: (id, d) => (id === IMG.HCPU ? pattern(d.length, 9) : d),
  });
  await run('wrong-image', 244, { answers: { [MSG.IMAGE_END]: ERR.FW_INVALID } }, async (l) => {
    await failing(() => new DfuSender(l).install(wrong), 'wrong-image');
  });

  // A byte of the second packet changed on the way: the watch asks again from there
  const loseCheck = (received) => () => {
    const b = new Uint8Array(8);
    put32(b, 4, received);
    return [{ exact: true, msg: message(MSG.LINK_LOSE_CHECK, b) }];
  };
  await run('bad-packet', 244, {}, async (l) => {
    l.opts.answers = { [MSG.IMAGE_PACKET]: onIndex(l, 2, loseCheck(1)) };
    const s = new DfuSender(l);
    tamper(s, MSG.IMAGE_PACKET, 2, (b) => { b[6 + PACKET_HEAD + 100] ^= 1; return b; });
    await s.install(pkg);
  });

  // The second packet lost: the third comes out of order, and the watch asks again
  await run('lost-packet', 244, {}, async (l) => {
    l.opts.answers = { [MSG.IMAGE_PACKET]: onIndex(l, 3, loseCheck(1)) };
    const s = new DfuSender(l);
    tamper(s, MSG.IMAGE_PACKET, 2, () => null);
    await s.install(pkg);
  });

  // The second of 5 packets lost; the watch's ask to go back reaches the sender only after it
  // has sent the fourth and the last: those dropped, the last asked again, and all of it then
  // taken (tests/dfu)
  const five = await testPackage(keys, {}, [{ id: IMG.HCPU, data: pattern(5 * 2048, 1) }]);
  await run('lost-in-flight', 244, { late: { id: MSG.LINK_LOSE_CHECK, messages: 2 } }, async (l) => {
    const firsts = new Set();
    l.opts.answers = {
      [MSG.IMAGE_PACKET]: (m, ml) => {
        const index = u16(m.body, 2);
        if ((index === 3 || index === 5) && !firsts.has(index)) {
          firsts.add(index);
          return loseCheck(1)();
        }
        const saved = ml.opts.answers;
        ml.opts.answers = {};
        const a = ml._answer(m);
        ml.opts.answers = saved;
        return a;
      },
    };
    const s = new DfuSender(l);
    tamper(s, MSG.IMAGE_PACKET, 2, () => null);
    await s.install(five);
  });

  // The main program reads back wrong (the test's sink spoils a byte): code 8 at its end
  await run('readback', 244, { answers: { [MSG.IMAGE_END]: ERR.FW_INVALID } }, async (l) => {
    await failing(() => new DfuSender(l).install(pkg), 'readback');
  });

  // JBM will not take the package (the test's sink says no room): code 3
  await run('refused', 244, { answers: { [MSG.INIT_EXT]: ERR.SPACE_NOT_ENOUGH } }, async (l) => {
    await failing(() => new DfuSender(l).install(pkg), 'refused');
  });

  // JBM, sent back to its menu by the page, stops at the second packet, a safe point:
  // refused out of turn, and nothing more is sent
  await run('stopped', 244, {}, async (l) => {
    l.opts.answers = { [MSG.IMAGE_PACKET]: onIndex(l, 2, () => {
      const body = new Uint8Array(2);
      put16(body, 0, ERR.USER_REJECT);
      return [{ id: MSG.IMAGE_PACKET_RSP, size: 2, code: ERR.USER_REJECT, body }];
    }) };
    await failing(() => new DfuSender(l).install(pkg), 'stopped');
  });

  // The sender gives up after the first packet
  await run('abort', 244, {}, async (l) => {
    const s = new DfuSender(l);
    // The second packet does not go out: the abort goes instead
    tamper(s, MSG.IMAGE_PACKET, 2, () => { s.abort(); return null; });
    await failing(() => s.install(pkg), 'abort');
  });

  // The page's Stop of a JBM (app.js's send()): after the first packet, the menu asked
  // for on the receiving screen and its answer waited for, then the abort, which goes in place
  // of the second packet
  await run('stop-abort', 244, {}, async (l) => {
    const s = new DfuSender(l);
    const r = new Remote(l, () => {});
    l.listeners = { ...l.listeners, [MSG.ANSWER_RSP]: (m) => r.pending.shift()?.take(u16(m.body, 0)) };
    let seen = 0;
    s.send = async (id, body) => {
      if (id === MSG.IMAGE_PACKET && ++seen === 2) {
        await r.answer(ANSWER.TO_MENU, SCREEN.RECEIVING);
        s.abort();
        return;
      }
      await Endpoint.prototype.send.call(s, id, body);
    };
    await failing(() => s.install(pkg), 'stop-abort');
  });

  // The whole of the made-up NAND, a block at a time, then the end
  await run('backup', 244, {}, async (l) => {
    const b = new BackupReceiver(l);
    await b.run();
    await b.end(true);
  });
  // The user said no
  await run('backup-declined', 244, { backup: 'declined' }, async (l) => {
    await failing(() => new BackupReceiver(l).info(), 'backup-declined');
  });

  // The page asks what the watch is, for another model than the Pro Max (an older page's Pro
  // Max+); then of a JBM that has not said yet, once
  await run('device-info', 244, {}, (l) => askDevice(l, 'hk10promaxplus'));
  await run('device-info-none', 244, { device: 'none' }, (l) =>
    askDevice(l, '', { tries: 1 }));

  // The page picked for a model, then the package: taken by a JBM that takes the watch
  // for the Pro Max, refused (SiFli's code 5) for the Pro Max+, which JBM does not
  // know. The device info is checked by its id alone, so that a JBM with a watch of its
  // own can play these too
  const anyInfo = { [MSG.DEVICE_INFO]: () => [{ id: MSG.DEVICE_INFO_RSP, size: 0, code: 0,
    body: deviceInfoMessage().subarray(4) }] };
  await run('pick-promax-good', 244, { answers: anyInfo }, async (l) => {
    await askDevice(l, 'hk10promax');
    await new DfuSender(l).install(pkg);
  });
  await run('pick-promaxplus-refused', 244,
    { answers: { ...anyInfo, [MSG.INIT_EXT]: ERR.HW_VERSION } }, async (l) => {
      await askDevice(l, 'hk10promaxplus');
      await failing(() => new DfuSender(l).install(pkg), 'pick-promaxplus-refused');
    });

  // The page as the watch's screen: the view asked for, the menu's backup pressed, then an
  // answer JBM has not got
  await run('remote', 244, {}, async (l) => {
    const views = [];
    const r = new Remote(l, (v) => views.push(v));
    await r.start();
    if (views.length !== 1 || views[0].screen !== 11) throw new Error('remote: no menu');
    await r.answer(ANSWER.BACKUP);
    await failing(() => r.answer(99), 'remote');
  });

  // The log window: subscribed from the start, the log RAM's oldest byte on; the crash record;
  // what comes next only; from a byte held; then stopped
  await run('log', 244, {}, async (l) => {
    let got = 0;
    const f = new LogFollower(l, (seq, b) => { got += b.length; });
    const s = await f.start(0);
    if (s.oldest !== 100 || got !== 1200) throw new Error('log: not all of it');
    if ((await f.crash()).thread !== 'gui') throw new Error('log: no crash');
    await f.start(NEW);
    await f.start(1000);
    if (got !== 1500) throw new Error('log: not from 1000');
    await f.stop();
  });
  // The command line: a line run, one that is not a command
  await run('shell', 244, {}, async (l) => {
    if ((await runCommand(l, 'devmem 0x20000000 32')).output !== 'ran: devmem 0x20000000 32\n') {
      throw new Error('shell: not run');
    }
    if ((await runCommand(l, 'nosuch')).ret !== -8) throw new Error('shell: no error');
  });
  // A build without one
  await run('shell-none', 244, { shell: 'none' }, async (l) => {
    await failing(() => runCommand(l, 'help'), 'shell-none');
  });
  // A program with no log RAM
  await run('log-none', 244, { log: 'none' }, async (l) => {
    const f = new LogFollower(l, () => {});
    await failing(() => f.start(0), 'log-none');
    await failing(() => f.crash(), 'log-none');
  });
  return out;
}

// What the page sends of a package picked, a zip's bytes
export async function recordPackage(zip) {
  const link = new ModelLink(244);
  await new DfuSender(link).install(await readPackage(zip));
  return link.recording();
}

// fn for the packet of that index (the first time), the model's plain answer for the others
function onIndex(link, index, fn) {
  let used = false;
  return (m, l) => {
    const saved = link.opts.answers;
    if (!used && u16(m.body, 2) === index) { used = true; return fn(m, l); }
    link.opts.answers = {};
    const a = l._answer(m);
    link.opts.answers = saved;
    return a;
  };
}

async function main() {
  const { values } = parseArgs({
    options: {
      keys: { type: 'string' }, output: { type: 'string', short: 'o' }, sys: { type: 'string' },
      package: { type: 'string' },
    },
  });
  if (values.package) {
    if (!values.output) throw new Error('--package needs -o FILE');
    const rec = await recordPackage(readFileSync(values.package));
    writeFileSync(values.output, rec);
    console.log(`${values.output}: ${rec.length} bytes`);
    return;
  }
  const dir = values.output || 'tests/dfu/rec';
  mkdirSync(dir, { recursive: true });
  let form;
  if (values.sys) {
    form = sparse(new Uint8Array(readFileSync(values.sys)));
    writeFileSync(join(dir, 'sys.form'), form);
    console.log(`sys.form: ${form.length} bytes`);
  }
  const recs = await scenarios(loadKeys(keyDir(values.keys)), form);
  for (const [name, rec] of Object.entries(recs)) {
    writeFileSync(join(dir, `${name}.rec`), rec);
    console.log(`${name}.rec: ${rec.length} bytes`);
  }
}

if (import.meta.url === `file://${process.argv[1]}`) main().catch((e) => { console.error(e); process.exit(1); });
