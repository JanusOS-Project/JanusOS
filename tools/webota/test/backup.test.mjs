// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The backup receiver against the stand-in watch: the file holds every page as the made-up
 * NAND has it; Stop, the link lost or the file not written ends it.
 */
import assert from 'node:assert/strict';
import test from 'node:test';

import { BackupReceiver, END, FLAG, endStatus, parseBackup } from '../src/backup.js';
import { DfuError, MSG, crc32, message, parseMessage, u16, u32 } from '../src/protocol.js';
import { atBoth, sealed } from './both.mjs';
import { ModelLink, NAND, NAND_4G, nandPage } from './model.mjs';

function file(parts) {
  const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
  let o = 0;
  for (const p of parts) { out.set(p, o); o += p.length; }
  return out;
}

function check(b) {
  const { geometry, pages } = parseBackup(file(b.fileParts()));
  assert.equal(geometry.blocks, NAND.blocks);
  assert.deepEqual(geometry.id, NAND.id);
  pages.forEach((p, i) => {
    const bad = Math.floor(i / NAND.pagesPerBlock) === NAND.badBlock;
    assert.equal(!!(p.flags & FLAG.BAD), bad, `page ${i}`);
    if (i === NAND.readErrPage) {
      assert.ok(p.flags & FLAG.READ_ERR);
      assert.equal(p.data.length, 0);
      return;
    }
    assert.equal(!!(p.flags & FLAG.ECC_FAIL), i === NAND.eccFailPage);
    assert.equal(p.corrected, i === NAND.correctedPage ? 2 : 0);
    assert.deepEqual(p.data, nandPage(i).data);
    assert.deepEqual(p.spare, nandPage(i).spare);
  });
}

atBoth('the whole NAND', async (link) => {
  const b = new BackupReceiver(await link(new ModelLink(244)));
  await b.run();
  await b.end(true);
  check(b);
});

atBoth('the link going in the middle ends it', async (link) => {
  // The link answers the first read, then nothing
  const l = new ModelLink(244);
  let reads = 0;
  l.opts.answers = {
    [MSG.BACKUP_READ]: (m, link) => {
      if (++reads > 1) return [];
      const saved = link.opts.answers;
      link.opts.answers = {};
      const a = link._answer(m);
      link.opts.answers = saved;
      return a;
    },
  };
  const b = new BackupReceiver(await link(l), { timeoutMs: 50 });
  await assert.rejects(b.run(), /no answer/);
  assert.equal(b.taken, NAND.pagesPerBlock);
  assert.equal(reads, 2);
});

atBoth('stopped from the page, at the next block', async (link) => {
  const l = new ModelLink(244);
  const b = new BackupReceiver(await link(l), { onProgress: () => b.abort(), pollMs: 1 });
  await assert.rejects(b.run(), /stopped/);
  // A block in, and no read asked after the stop
  assert.equal(b.taken, NAND.pagesPerBlock);
  assert.equal(l.records.filter(([t, w]) => t === 1 && w[4] === MSG.BACKUP_READ).length, 1);
});

atBoth('the end tells the watch why the backup is not whole', async (link) => {
  const ends = [];
  const l = new ModelLink(244, { answers: { [MSG.BACKUP_END]: (m) => {
    ends.push(m.body[0]);
    return [{ exact: true, msg: message(MSG.BACKUP_END_RSP, new Uint8Array(2)) }];
  } } });
  const b = new BackupReceiver(await link(l));
  await b.info();
  for (const [e, want] of [[new Error('stopped'), END.STOPPED], [{ damaged: true }, END.DAMAGED],
    [{ unread: true }, END.UNREAD], [{ unkept: true }, END.UNKEPT]]) {
    assert.equal(endStatus(e), want);
    await b.end(endStatus(e));
  }
  await b.end(true);
  assert.deepEqual(ends, [1, 2, 3, 4, 0]);
});

atBoth('stopped while waiting for the watch to say yes', async (link) => {
  const l = new ModelLink(244, { backup: 'wait' });
  const b = new BackupReceiver(await link(l), { pollMs: 1 });
  setTimeout(() => b.abort(), 20);
  await assert.rejects(b.info(), /stopped/);
});

atBoth('a wait over a lost link fails as soon as it is said to be lost', async (link) => {
  const l = new ModelLink(244);
  l.opts.answers = { [MSG.BACKUP_INFO]: () => [] };
  const b = new BackupReceiver(await link(l), { timeoutMs: 60000 });
  const t0 = Date.now();
  const p = b.info();
  setTimeout(() => b.lost(new DfuError('the watch went')), 20);
  await assert.rejects(p, /the watch went/);
  assert.ok(Date.now() - t0 < 5000);
});

atBoth('the user said no', async (link) => {
  await assert.rejects(new BackupReceiver(await link(new ModelLink(244, { backup: 'declined' }))).info(), /code 11/);
});

atBoth('a page damaged on the way is noticed', async (link) => {
  const l = new ModelLink(244);
  l.opts.answers = {
    [MSG.BACKUP_READ]: (m, link) => {
      delete link.opts.answers[MSG.BACKUP_READ];
      const a = link._answer(m);
      a[1].msg[100] ^= 1;
      return a;
    },
  };
  await assert.rejects(new BackupReceiver(await link(l)).run(), /CRC/);
});

atBoth('a range of pages, across a block, not on a block start', async (link) => {
  // Pages 3 to 9: the last of block 0, the bad block 1, two of block 2 (one past the ECC)
  const range = { name: 'part', base: 3 * NAND.pageSize, size: 7 * NAND.pageSize - 100 };
  const l = new ModelLink(244);
  const b = new BackupReceiver(await link(l), { range });
  await b.run();
  await b.end(true);
  // The watch told the range, to count its progress over (dfu/backup.c)
  const info = l.records.filter(([t, w]) => t === 1 && w[1] === 0).map(([, w]) => parseMessage(w.subarray(4)))
    .find((m) => m.id === MSG.BACKUP_INFO);
  assert.deepEqual([u32(info.body, 0), u32(info.body, 4)], [range.base, range.size]);
  const { geometry, range: r, pages } = parseBackup(file(b.fileParts()));
  assert.equal(geometry.pageSize, NAND.pageSize);
  assert.deepEqual(r, { first: 3, pages: 7, name: 'part' });
  pages.forEach((p, k) => {
    const i = 3 + k;
    assert.equal(!!(p.flags & FLAG.BAD), Math.floor(i / NAND.pagesPerBlock) === NAND.badBlock);
    assert.deepEqual(p.data, nandPage(i).data, `page ${i}`);
  });
  const data = file(b.dataParts());
  assert.equal(data.length, 7 * NAND.pageSize);
  assert.deepEqual(data.subarray(0, NAND.pageSize), nandPage(3).data);
});

atBoth('a range with a page not read comes flat with 0xff in its place', async (link) => {
  const range = { name: 'p', base: NAND.readErrPage * NAND.pageSize, size: NAND.pageSize };
  const b = new BackupReceiver(await link(new ModelLink(244)), { range });
  await b.run();
  const data = file(b.dataParts());
  assert.equal(data.length, NAND.pageSize);
  assert.ok(data.every((x) => x === 0xff));
});

atBoth('a range past the chip is cut to it', async (link) => {
  const last = NAND.pagesPerBlock * NAND.blocks - 1;
  const b = new BackupReceiver(await link(new ModelLink(244)), {
    range: { name: 'end', base: last * NAND.pageSize, size: 10 * NAND.pageSize },
  });
  await b.run();
  assert.equal(b.pages.length, 1);
});

atBoth('a 4 Gbit chip of 256 KB blocks: its geometry, a range across a block, its last pages', async (link) => {
  const l = await link(new ModelLink(244, { nand: NAND_4G }));
  // Pages 126 to 130 of block 0 and 1, then the bad block 1023's first two
  for (const [first, n] of [[126, 5], [1023 * 128, 2], [NAND_4G.blocks * 128 - 2, 2]]) {
    const range = { name: 'r', base: first * NAND_4G.pageSize, size: n * NAND_4G.pageSize };
    const b = new BackupReceiver(l, { range });
    await b.run();
    await b.end(true);
    const { geometry, range: r, pages } = parseBackup(file(b.fileParts()));
    assert.equal(geometry.spareSize, 128);
    assert.equal(geometry.pagesPerBlock, 128);
    assert.equal(geometry.blocks, 2048);
    assert.deepEqual(geometry.id, NAND_4G.id);
    assert.deepEqual(r, { first, pages: n, name: 'r' });
    pages.forEach((p, k) => {
      const i = first + k;
      assert.equal(!!(p.flags & FLAG.BAD), Math.floor(i / 128) === NAND_4G.badBlock, `page ${i}`);
      assert.deepEqual(p.data, nandPage(i, NAND_4G).data, `page ${i}`);
      assert.deepEqual(p.spare, nandPage(i, NAND_4G).spare, `page ${i}`);
    });
  }
});

// A sink that keeps what is written to it, and the most pages the receiver held at a write
function keepingSink(b) {
  const parts = [];
  const sink = {
    held: 0,
    write: async (bytes) => {
      parts.push(bytes.slice());
      sink.held = Math.max(sink.held, b().pages.length);
    },
    bytes: () => file(parts),
  };
  return sink;
}

atBoth('written as it comes, a block at a time', async (link) => {
  let b = null;
  const sink = keepingSink(() => b);
  b = new BackupReceiver(await link(new ModelLink(244)), { sink });
  await b.run();
  assert.equal(b.pages.length, 0);
  assert.ok(sink.held <= NAND.pagesPerBlock);
  const { geometry, pages } = parseBackup(sink.bytes());
  assert.equal(geometry.blocks, NAND.blocks);
  assert.equal(pages.length, NAND.pagesPerBlock * NAND.blocks);
  pages.forEach((p, i) => {
    if (i !== NAND.readErrPage) assert.deepEqual(p.data, nandPage(i).data, `page ${i}`);
  });
});

atBoth('a sink that fails ends it, the page not keeping it', async (link) => {
  const parts = [];
  const sink = {
    write: async (bytes) => {
      if (parts.length === 1) throw new Error('disk full');
      parts.push(bytes.slice());
    },
  };
  const b = new BackupReceiver(await link(new ModelLink(244)), { sink });
  const e = await b.run().then(() => null, (x) => x);
  assert.match(e.message, /disk full/);
  assert.equal(endStatus(e), END.UNKEPT);
  // The head only: the first block's write failed
  assert.equal(parts.length, 1);
});

/*
 * The file read as it is written, never whole: its head, then each page checked against the
 * 4 Gbit chip's, a running count; what is left of a page cut between two writes kept for the next.
 * range, the head has one, from the chip's first page on
 */
function streamCheck(nand, range) {
  let left = new Uint8Array(0), head = false, next = 0;
  return {
    get pages() { return next; },
    write(bytes) {
      const buf = new Uint8Array(left.length + bytes.length);
      buf.set(left); buf.set(bytes, left.length);
      let off = 0;
      if (!head) {
        assert.equal(String.fromCharCode(...buf.subarray(0, 8)), 'JNSBKUP1');
        assert.equal(u32(buf, 8), range ? 2 : 1);
        assert.equal(u32(buf, 16), nand.spareSize);
        assert.equal(u32(buf, 20), nand.pagesPerBlock);
        assert.equal(u32(buf, 24), nand.blocks);
        off = range ? 96 : 64;
        head = true;
      }
      while (buf.length - off >= 16) {
        const dlen = u16(buf, off + 6), slen = u16(buf, off + 8), end = off + 16 + dlen + slen;
        if (end > buf.length) break;
        assert.equal(u32(buf, off), next);
        const want = nandPage(next, nand);
        assert.equal(buf[off + 4] & 1, Math.floor(next / nand.pagesPerBlock) === nand.badBlock ? 1 : 0);
        assert.ok(Buffer.compare(buf.subarray(off + 16, off + 16 + dlen), want.data) === 0, `page ${next}`);
        assert.ok(Buffer.compare(buf.subarray(off + 16 + dlen, end), want.spare) === 0, `page ${next}`);
        assert.equal(crc32(buf.subarray(off + 16, end)), u32(buf, off + 12));
        next++;
        off = end;
      }
      left = buf.slice(off);
    },
  };
}

async function neverHeld(link, total, range) {
  const sink = streamCheck(NAND_4G, range);
  let most = 0, b = null;
  b = new BackupReceiver(link, {
    range, sink: { write: (bytes) => { most = Math.max(most, b.pages.length); sink.write(bytes); } },
  });
  await b.run();
  await b.end(true);
  assert.equal(b.taken, total);
  assert.equal(sink.pages, total);
  assert.equal(b.pages.length, 0);
  // Never more than a block's pages, 256 KB, held at once
  assert.ok(most <= NAND_4G.pagesPerBlock, `${most} pages held`);
}

test('the whole 4 Gbit chip, 512 MB, written as it comes and never held', () =>
  neverHeld(new ModelLink(512, { nand: NAND_4G }), NAND_4G.pagesPerBlock * NAND_4G.blocks));

// What the size alone shows is shown above: here enough blocks to see that they are not kept
test('the first 16 MB of it, written as it comes and never held, sealed', async () => {
  const total = 64 * NAND_4G.pagesPerBlock;
  await neverHeld(await sealed(new ModelLink(512, { nand: NAND_4G })), total,
    { name: 'start', base: 0, size: total * NAND_4G.pageSize });
});
