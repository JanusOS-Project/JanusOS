// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Sending a package to the watch over SiFli's DFU protocol, for code images: to the watch's own
 * firmware, which takes JBM this way, and to JBM, which takes Janus (dfu answers it).
 *
 *   FILE_INIT (no resource files) -> INIT_EXT (the control packet) -> INIT_COMPLETED_EXT ->
 *   per image: IMAGE_START, IMAGE_PACKET x n, IMAGE_END -> TRANSMISSION_END
 *
 * A packet is answered every rspFreq packets and after the last; with rspFreq 0, only after
 * the last. SiFli's DFU answers so too
 * (middleware/dfu/sol/dfu_ctrl_ext_sol.c of the SDK, curr_pkt_num % num_of_rsp). A LINK_LOSE_CHECK from the watch says which packets it has:
 * the sending goes on after them. JBM, sent back to its menu by the page, stops at the
 * next packet, answered DFU_ERR_USER_REJECT out of turn: the package ends there.
 *
 * The packets are handed to the browser as fast as it takes them, faster than the radio sends
 * them and the watch writes them to its NAND: the answer to the last of an image comes once the
 * watch has had and written all the browser held, which for 7 MB of /sys is minutes after the
 * last was handed over on a slow link. It is waited for as long as the image would take at
 * ACK_RATE, the timeout at least; onWait says so, and again as the package's end is waited for,
 * which the watch checks before it answers.
 */
import { Endpoint, DfuError, MSG, ERR, PACKET_DATA, PACKET_HEAD, put16, put32, u16, u32 } from './protocol.js';

const PACKET = PACKET_DATA + PACKET_HEAD;
// Senders from this version on number packets in 4 bytes (SiFli's dfu_image_send_packet_v2_t)
const VERSION_V2 = 102;
// The slowest an image goes, in bytes a millisecond: well under the 37 to 75 KB/s the watch has
// been seen to take /sys in pages at (README.md)
export const ACK_RATE = 10;

// A refusal of what, with the watch's code: stopped, as the page sent it back to its menu
// (DFU_ERR_USER_REJECT)
function refused(what, code) {
  return new DfuError(code === ERR.USER_REJECT ? 'the watch stopped it' : `${what} refused`, code);
}

export class DfuSender extends Endpoint {
  /**
   * @param link   { mtu, write(bytes) -> Promise, onNotify }
   * @param opts   log(level, text), onProgress(done, total), onWait(text) (what is waited for,
   *               where the progress stops a while), rspFreq, version (100),
   *               timeoutMs
   */
  constructor(link, opts = {}) {
    super(link, opts);
    this.onProgress = opts.onProgress || (() => {});
    this.onWait = opts.onWait || (() => {});
    this.rspFreq = opts.rspFreq ?? 0;
    this.version = opts.version ?? 100;
    this.aborted = false;
  }

  /*
   * Give up, the watch told so (ABORT) in place of the next packet, or at
   * once if an answer was waited for. before, if given, is done first, with no packet going:
   * what the watch is to have before the ABORT, which a link full of packets could lose
   */
  abort(before = null) {
    this.aborted = true;
    this.before = before;
    // A wait for an answer, as for the last packets' long one, fails now
    this.lost(new DfuError('aborted'));
  }

  // The ABORT, once, after what is to go before it
  async _tellAbort() {
    if (this.told) return;
    this.told = true;
    if (this.before) await this.before().catch(() => {});
    await this.send(MSG.ABORT, Uint8Array.of(0, 0));
  }

  /**
   * @param pkg   { ctrl: Uint8Array, images: [{ id, body }] }, body as in outapp.bin: packets of
   *              a 32-byte hash, a 4-byte offset and up to 2048 bytes
   */
  async install(pkg) {
    this.aborted = false;
    this.told = false;
    this.before = null;
    this.whole = false;
    try {
      await this._install(pkg);
    } catch (e) {
      if (this.aborted) await this._tellAbort().catch(() => {});
      throw e;
    }
  }

  async _install(pkg) {
    await this._fileInit();

    this.log(5, `control packet, ${pkg.ctrl.length} bytes`);
    const r = await this.request(MSG.INIT_EXT, pkg.ctrl, MSG.INIT_EXT_RSP);
    if (u16(r.body, 0) === ERR.HW_VERSION)
      throw new DfuError('the watch is not the model picked, or one JanusOS is not for', ERR.HW_VERSION);
    if (u16(r.body, 0) !== ERR.NONE) throw new DfuError('the watch refused the package', u16(r.body, 0));
    await this.send(MSG.INIT_COMPLETED_EXT, Uint8Array.of(0));

    const imgs = pkg.images;
    const total = imgs.reduce((n, i) => n + i.body.length, 0);
    let before = 0;
    for (let i = 0; i < imgs.length; i++) {
      await this._image(imgs[i], i + 1 < imgs.length, before, total);
      before += imgs[i].body.length;
    }

    this.log(5, 'transmission end');
    this.onWait('the watch checks the package');
    // From here on the watch may restart into it
    this.whole = true;
    const e = await this.request(MSG.TRANSMISSION_END, Uint8Array.of(0), MSG.END_IND);
    if (e.body[0] !== ERR.NONE) throw new DfuError('the watch did not take the package', e.body[0]);
    this.onProgress(total, total);
  }

  async _fileInit() {
    // count, total length, phone type 2, version length 4, version
    const b = new Uint8Array(16);
    put32(b, 0, 0); put32(b, 4, 0); put16(b, 8, 2); put16(b, 10, 4); put32(b, 12, this.version);
    const r = await this.request(MSG.FILE_INIT, b, MSG.FILE_INIT_RSP);
    const code = u16(r.body, 0);
    // 14: nothing to update of the resource files, taken as fine
    if (code !== ERR.NONE && code !== ERR.UPDATING) throw new DfuError('file init refused', code);
  }

  _packet(img, index) {
    const data = img.body.subarray((index - 1) * PACKET, Math.min(index * PACKET, img.body.length));
    const head = this.version >= VERSION_V2 ? 8 : 6;
    const b = new Uint8Array(head + data.length);
    if (head === 8) {
      put32(b, 0, index); put16(b, 4, img.id); put16(b, 6, data.length);
    } else {
      b[0] = img.id; put16(b, 2, index); put16(b, 4, data.length);
    }
    b.set(data, head);
    return b;
  }

  /*
   * Where a LINK_LOSE_CHECK in the queue says to go on from, or 0 if there is none; a packet
   * refused out of turn, as JBM stopping at a safe point, ends the package
   */
  _rewind() {
    for (let i = 0; i < this.queue.length; i++) {
      const m = this.queue[i];
      if (m.id === MSG.LINK_LOSE_CHECK) {
        this.queue.splice(i, 1);
        return u32(m.body, 4) + 1;
      }
      if (m.id === MSG.IMAGE_PACKET_RSP && u16(m.body, 0) !== ERR.NONE) {
        this.queue.splice(i, 1);
        throw refused('a packet', u16(m.body, 0));
      }
      throw new DfuError(`answer ${m.id} in the middle of the packets`);
    }
    return 0;
  }

  async _image(img, more, before, total) {
    const packets = Math.ceil(img.body.length / PACKET);
    this.log(5, `image ${img.id}: ${img.body.length} bytes, ${packets} packets`);
    const s = new Uint8Array(10);
    put32(s, 0, img.body.length); put32(s, 4, packets); s[8] = this.rspFreq; s[9] = img.id;
    const r = await this.request(MSG.IMAGE_START, s, MSG.IMAGE_START_RSP, 300000);
    if (u16(r.body, 0) !== ERR.NONE) throw refused(`image ${img.id}`, u16(r.body, 0));

    for (let index = 1; index <= packets;) {
      if (this.aborted) {
        await this._tellAbort();
        throw new DfuError('aborted');
      }
      const back = this._rewind();
      if (back) {
        this.log(15, `the watch goes on from packet ${back}`);
        index = back;
        continue;
      }
      const ack = index === packets || (this.rspFreq !== 0 && index % this.rspFreq === 0);
      await this.send(MSG.IMAGE_PACKET, this._packet(img, index));
      if (ack) {
        if (index === packets) this.onWait('the watch takes the rest of it in');
        const a = await this.next(index === packets ?
          Math.max(this.timeoutMs, img.body.length / ACK_RATE) : this.timeoutMs);
        if (a.id === MSG.LINK_LOSE_CHECK) {
          index = u32(a.body, 4) + 1;
          this.log(15, `the watch goes on from packet ${index}`);
          continue;
        }
        if (a.id !== MSG.IMAGE_PACKET_RSP) throw new DfuError(`answer ${a.id} to packet ${index}`);
        if (u16(a.body, 0) !== ERR.NONE) throw refused(`packet ${index}`, u16(a.body, 0));
      }
      this.onProgress(before + Math.min(index * PACKET, img.body.length), total);
      index++;
    }

    const e = await this.request(MSG.IMAGE_END, Uint8Array.of(img.id, more ? 1 : 0), MSG.IMAGE_END_RSP, 300000);
    if (u16(e.body, 0) !== ERR.NONE) throw new DfuError(`image ${img.id} did not check out`, u16(e.body, 0));
  }
}
