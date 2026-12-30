// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Taking a backup of the watch's NAND, as JBM sends it (dfu/backup.c has the messages): every page
 * of every block, or of a range of pages such as a partition, as it is, with its spare bytes, the
 * blocks marked bad and what the ECC said. The page asks for a block at a time and checks each
 * page's CRC-32. A lost link ends it, as it does on the watch: a backup asked for again starts from
 * page 0.
 *
 * The file is kept in memory, or, given a sink (opts.sink, Chrome's showSaveFilePicker()
 * writable), written as it comes: its head once the chip is known, then each block's pages as
 * the block ends, so that a chip of 512 MB is never held whole.
 *
 * Its end tells the watch why it is not whole (END), for its menu to say.
 *
 * Pages are counted on the chip as it is, not through the watch's own firmware's bad block layer:
 * a partition read by its offsets is the partition as long as no block before its end has
 * been remapped, which on one Pro Max holds up to block 113 (0xe20000).
 *
 * The file it makes:
 *
 *   head, 64 bytes: "JNSBKUP1", version (4), page size, spare size, pages a block, blocks (4
 *   each), NAND ID length (1), NAND ID (8), 3 zero bytes, then at 40 the length (1) and the
 *   key (ASCII, up to 23) of the watch picked on the page (src/watches.js), 0 for none, zeros;
 *   version 1 has the whole chip; version 2 a range, and 32 bytes more: its first page and its
 *   pages (4 each), the length (1) and the name (ASCII, up to 23) of what it holds;
 *   then every page in order, as BACKUP_PAGE carries it: page number (4), flags (1: bit 0 bad
 *   block, bit 1 ECC failed, bit 2 not read), bits corrected (1), data length (2), spare length
 *   (2), 2 zero bytes, CRC-32 of data and spare bytes (4), the data, the spare bytes.
 */
import { Endpoint, DfuError, MSG, ERR, crc32, put32, u16, u32 } from './protocol.js';

export const FILE_MAGIC = 'JNSBKUP1';
export const FILE_HEAD = 64;
export const RANGE_HEAD = 32;
export const PAGE_HEAD = 16;
export const FLAG = { BAD: 1, ECC_FAIL: 2, READ_ERR: 4 };
/*
 * BACKUP_END's status: whole, or why not, as the watch's menu says it (dfu/backup.c):
 * stopped, a page not whole, the watch could not read, the page could not keep it, another
 * chip (of a backup gone on with, which the page no longer does)
 */
export const END = { WHOLE: 0, STOPPED: 1, DAMAGED: 2, UNREAD: 3, UNKEPT: 4, OTHER_CHIP: 5 };

// The END for what a backup failed with
export function endStatus(e) {
  if (e?.unkept) return END.UNKEPT;
  if (e?.unread) return END.UNREAD;
  if (e?.damaged) return END.DAMAGED;
  return END.STOPPED;
}

export class BackupReceiver extends Endpoint {
  /**
   * @param opts  log(level, text), onProgress(pages, total), pollMs (how often to ask while
   *              the watch waits for the user), timeoutMs, watch (the key of the watch
   *              picked, for the file's head), range ({ name, base, size } in bytes from the
   *              chip's start, rounded out to whole pages; none for the whole chip), sink
   *              ({ write(bytes) } whose write may return a promise: the file written to it as
   *              it comes, nothing of it kept)
   */
  constructor(link, opts = {}) {
    super(link, opts);
    this.watch = opts.watch || '';
    this.range = opts.range || null;
    this.onProgress = opts.onProgress || (() => {});
    this.pollMs = opts.pollMs ?? 1000;
    this.sink = opts.sink || null;
    this.geometry = null;
    // The pages kept, without a sink; those not yet written to it, with one
    this.pages = [];
    this.next_ = 0;
    this.headDone = false;
    this.aborted = false;
  }

  // The pages taken so far
  get taken() { return this.next_; }

  // Stop at the next block, or while waiting for the watch to say yes: info() or run() then throws
  abort() { this.aborted = true; }

  // The NAND's geometry, once the watch has said yes; throws if it said no
  async info() {
    for (;;) {
      if (this.aborted) throw new DfuError('stopped');
      // The range, for the watch to count its progress over (dfu/backup.c)
      const ask = new Uint8Array(this.range ? 8 : 0);
      if (this.range) { put32(ask, 0, this.range.base); put32(ask, 4, this.range.size); }
      const r = await this.request(MSG.BACKUP_INFO, ask, MSG.BACKUP_INFO_RSP);
      const b = r.body, code = u16(b, 0);
      if (code === ERR.NONE) {
        const g = {
          version: u16(b, 2), pageSize: u32(b, 4), spareSize: u32(b, 8),
          pagesPerBlock: u32(b, 12), blocks: u32(b, 16), id: b.slice(21, 21 + b[20]),
        };
        this.geometry = g;
        return g;
      }
      if (code !== ERR.NOT_READY) throw new DfuError('the watch will not send a backup', code);
      await new Promise((r) => setTimeout(r, this.pollMs));
    }
  }

  // The bytes of count pages from first on, data only, without taking them into the backup
  async peek(first, count) {
    const b = new Uint8Array(8);
    put32(b, 0, first); put32(b, 4, count);
    await this.send(MSG.BACKUP_READ, b);
    const out = [];
    for (;;) {
      const m = await this.next();
      if (m.id === MSG.BACKUP_PAGE) {
        const index = u32(m.body, 0), dlen = u16(m.body, 6), slen = u16(m.body, 8);
        if (index !== first + out.length || m.body.length !== PAGE_HEAD + dlen + slen ||
            crc32(m.body.subarray(PAGE_HEAD)) !== u32(m.body, 12))
          throw new DfuError(`page ${index} damaged`);
        out.push(m.body.slice(PAGE_HEAD, PAGE_HEAD + dlen));
        continue;
      }
      if (m.id !== MSG.BACKUP_READ_DONE) throw new DfuError(`answer ${m.id} to a read`);
      if (u16(m.body, 0) !== ERR.NONE) throw new DfuError('the watch could not read', u16(m.body, 0));
      break;
    }
    const all = new Uint8Array(out.reduce((n, p) => n + p.length, 0));
    let o = 0;
    for (const p of out) { all.set(p, o); o += p.length; }
    return all;
  }

  get chipPages() { return this.geometry.pagesPerBlock * this.geometry.blocks; }

  // The first page taken, and how many: the range's, cut to the chip, or the whole chip
  get first() {
    return this.range ? Math.floor(this.range.base / this.geometry.pageSize) : 0;
  }

  get total() {
    if (!this.range) return this.chipPages;
    const g = this.geometry, end = Math.ceil((this.range.base + this.range.size) / g.pageSize);
    return Math.max(0, Math.min(end, this.chipPages) - this.first);
  }

  // Take every page, to the end
  async run() {
    if (!this.geometry) await this.info();
    try {
      await this._run();
    } finally {
      await this._flush();
    }
  }

  // The pages taken and not yet written to the sink, written, after the head if not yet
  async _flush() {
    if (!this.sink) return;
    if (!this.headDone) {
      await this._write(this.head());
      this.headDone = true;
    }
    if (!this.pages.length) return;
    const pages = this.pages, out = new Uint8Array(pages.reduce((n, p) => n + p.length, 0));
    let o = 0;
    for (const p of pages) { out.set(p, o); o += p.length; }
    await this._write(out);
    // Dropped once written: kept, a write that failed is made again by the next
    this.pages = this.pages.slice(pages.length);
  }

  // The sink's write, a failure of it one the watch is told of as the page's (END.UNKEPT)
  async _write(bytes) {
    try {
      await this.sink.write(bytes);
    } catch (e) {
      throw Object.assign(new DfuError(`the file could not be written: ${e.message}`), { unkept: true });
    }
  }

  async _run() {
    const g = this.geometry, first = this.first;
    while (this.next_ < this.total) {
      if (this.aborted) throw new DfuError('stopped');
      const at = first + this.next_;
      // A block at a time, as the watch reads them, so a range not on a block's start lines up
      const count = Math.min(g.pagesPerBlock - (at % g.pagesPerBlock), this.total - this.next_);
      await this.send(MSG.BACKUP_READ, (() => {
        const b = new Uint8Array(8);
        put32(b, 0, at); put32(b, 4, count);
        return b;
      })());
      for (;;) {
        const m = await this.next();
        if (m.id === MSG.BACKUP_PAGE) { this._page(m.body); continue; }
        if (m.id !== MSG.BACKUP_READ_DONE) throw new DfuError(`answer ${m.id} to a read`);
        const code = u16(m.body, 0);
        if (code !== ERR.NONE)
          throw Object.assign(new DfuError('the watch could not read', code), { unread: true });
        if (u32(m.body, 4) !== first + this.next_)
          throw Object.assign(new DfuError('pages missing in a read'), { damaged: true });
        break;
      }
      await this._flush();
      this.onProgress(this.next_, this.total);
    }
  }

  _page(b) {
    const index = u32(b, 0), dlen = u16(b, 6), slen = u16(b, 8), due = this.first + this.next_;
    const bad = (text) => Object.assign(new DfuError(text), { damaged: true });
    if (index !== due) throw bad(`page ${index} where ${due} was due`);
    if (this.next_ >= this.total) throw bad(`page ${index} past the end`);
    if (b.length !== PAGE_HEAD + dlen + slen) throw bad(`page ${index} cut short`);
    const body = b.subarray(PAGE_HEAD);
    if (crc32(body) !== u32(b, 12)) throw bad(`page ${index}: CRC does not match`);
    this.pages.push(b.slice());
    this.next_++;
  }

  // Tell the watch the backup is over: whole (true or END.WHOLE), given up (false), or why not (END)
  async end(status) {
    const b = new Uint8Array(2);
    b[0] = status === true ? END.WHOLE : status === false ? END.STOPPED : status;
    await this.request(MSG.BACKUP_END, b, MSG.BACKUP_END_RSP);
  }

  // The file, as parts for a Blob (the whole chip is some 132 MB), without a sink
  fileParts() {
    return [this.head(), ...this.pages];
  }

  // The file's head, for the chip and the range
  head() {
    const g = this.geometry, h = new Uint8Array(FILE_HEAD + (this.range ? RANGE_HEAD : 0));
    for (let i = 0; i < 8; i++) h[i] = FILE_MAGIC.charCodeAt(i);
    put32(h, 8, this.range ? 2 : 1); put32(h, 12, g.pageSize); put32(h, 16, g.spareSize);
    put32(h, 20, g.pagesPerBlock); put32(h, 24, g.blocks);
    h[28] = g.id.length; h.set(g.id, 29);
    const w = this.watch.slice(0, FILE_HEAD - 41);
    h[40] = w.length;
    for (let i = 0; i < w.length; i++) h[41 + i] = w.charCodeAt(i);
    if (this.range) {
      const n = this.range.name.slice(0, RANGE_HEAD - 9);
      put32(h, FILE_HEAD, this.first); put32(h, FILE_HEAD + 4, this.total);
      h[FILE_HEAD + 8] = n.length;
      for (let i = 0; i < n.length; i++) h[FILE_HEAD + 9 + i] = n.charCodeAt(i);
    }
    return h;
  }

  // The data bytes of the pages taken, one after the other, as parts for a Blob: what the
  // range holds, the way a flat image of it reads; a page not read comes as 0xff. Without a
  // sink
  dataParts() {
    const size = this.geometry.pageSize;
    return this.pages.map((b) => {
      const dlen = u16(b, 6);
      return dlen === size ? b.subarray(PAGE_HEAD, PAGE_HEAD + dlen) : new Uint8Array(size).fill(0xff);
    });
  }
}

// Read a backup file back: its geometry, its range and its pages, each checked; throws if it
// is not whole
export function parseBackup(file) {
  const magic = String.fromCharCode(...file.subarray(0, 8)), version = u32(file, 8);
  if (magic !== FILE_MAGIC || (version !== 1 && version !== 2)) throw new Error('not a backup file');
  const g = {
    pageSize: u32(file, 12), spareSize: u32(file, 16), pagesPerBlock: u32(file, 20),
    blocks: u32(file, 24), id: file.slice(29, 29 + file[28]),
    watch: String.fromCharCode(...file.subarray(41, 41 + file[40])),
  };
  let range = null, head = FILE_HEAD;
  if (version === 2) {
    range = {
      first: u32(file, FILE_HEAD), pages: u32(file, FILE_HEAD + 4),
      name: String.fromCharCode(...file.subarray(FILE_HEAD + 9, FILE_HEAD + 9 + file[FILE_HEAD + 8])),
    };
    head += RANGE_HEAD;
  }
  const first = range ? range.first : 0, want = range ? range.pages : g.pagesPerBlock * g.blocks;
  const pages = [];
  for (let off = head; off < file.length;) {
    const dlen = u16(file, off + 6), slen = u16(file, off + 8);
    const body = file.subarray(off + PAGE_HEAD, off + PAGE_HEAD + dlen + slen);
    if (u32(file, off) !== first + pages.length || body.length !== dlen + slen ||
        crc32(body) !== u32(file, off + 12))
      throw new Error(`page ${first + pages.length} is damaged`);
    pages.push({
      flags: file[off + 4], corrected: file[off + 5],
      data: body.subarray(0, dlen), spare: body.subarray(dlen),
    });
    off += PAGE_HEAD + dlen + slen;
  }
  if (pages.length !== want) throw new Error('pages missing');
  return { geometry: g, range, pages };
}
