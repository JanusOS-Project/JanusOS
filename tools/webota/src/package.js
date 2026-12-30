// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Packages, as the watch's own firmware takes them and dfu does:
 *
 *   ota/ctrl_packet.bin  the control packet, see dfu/pkg.c
 *   ota/outapp.bin       image 0, the main program (Janus, or JBM)
 *   ota/res.bin          image 3, a file system image (Janus's /sys), ours only
 *   ota/sys.bin          image 11, the same in pages, those not all 0xff only (sparse()), ours
 *   ota/jbm.bin    image 9, JBM's own update, ours only
 *   ota/ota.ini          what the phone app reads: cpu_mode, flash_type; and in a section of ours,
 *                        [janus], the model the programs are built for, which only the page reads
 *
 * An image file is its bytes in packets: SHA-256 of up to 2048 bytes (32), their offset in the
 * image (4), the bytes. Reading a zip works in a browser and in node; making a package needs
 * the signing key and node's crypto, so only mkpkg.mjs does.
 */
import { IMG, PACKET_DATA, PACKET_HEAD, crc32, put16, put32, u16, u32 } from './protocol.js';

const IMAGE_FILES = [
  { id: IMG.HCPU, name: 'ota/outapp.bin' },
  { id: IMG.RES, name: 'ota/res.bin' },
  { id: IMG.JBM, name: 'ota/jbm.bin' },
  { id: IMG.RAM, name: 'ota/ram.bin' },
  { id: IMG.SYS_SPARSE, name: 'ota/sys.bin' },
];

// ---- zip

async function inflateRaw(bytes) {
  const ds = new DecompressionStream('deflate-raw');
  const out = new Response(new Blob([bytes]).stream().pipeThrough(ds));
  return new Uint8Array(await out.arrayBuffer());
}

// The files of a zip, by name: stored or deflated entries, as the stock packages have them
export async function readZip(buf) {
  const z = new Uint8Array(buf);
  let eocd = -1;
  for (let i = z.length - 22; i >= Math.max(0, z.length - 65557); i--) {
    if (u32(z, i) === 0x06054b50) { eocd = i; break; }
  }
  if (eocd < 0) throw new Error('not a zip file');
  const count = u16(z, eocd + 10);
  let p = u32(z, eocd + 16);
  const files = {};
  for (let n = 0; n < count; n++) {
    if (u32(z, p) !== 0x02014b50) throw new Error('broken zip directory');
    const method = u16(z, p + 10), csize = u32(z, p + 20), nlen = u16(z, p + 28);
    const xlen = u16(z, p + 30), clen = u16(z, p + 32), local = u32(z, p + 42);
    const name = new TextDecoder().decode(z.subarray(p + 46, p + 46 + nlen)).replace(/\\/g, '/');
    p += 46 + nlen + xlen + clen;
    if (name.endsWith('/')) continue;
    const start = local + 30 + u16(z, local + 26) + u16(z, local + 28);
    const data = z.subarray(start, start + csize);
    if (method === 0) files[name] = data.slice();
    else if (method === 8) files[name] = await inflateRaw(data);
    else throw new Error(`${name}: zip method ${method} not supported`);
  }
  return files;
}

// A zip of the files, stored as they are
export function writeZip(files) {
  const enc = new TextEncoder(), parts = [], dir = [];
  let off = 0;
  for (const [name, data] of Object.entries(files)) {
    const n = enc.encode(name), crc = crc32(data);
    const h = new Uint8Array(30 + n.length);
    put32(h, 0, 0x04034b50); put16(h, 4, 20); put32(h, 14, crc);
    put32(h, 18, data.length); put32(h, 22, data.length); put16(h, 26, n.length);
    h.set(n, 30);
    const d = new Uint8Array(46 + n.length);
    put32(d, 0, 0x02014b50); put16(d, 4, 20); put16(d, 6, 20); put32(d, 16, crc);
    put32(d, 20, data.length); put32(d, 24, data.length); put16(d, 28, n.length);
    put32(d, 42, off); d.set(n, 46);
    parts.push(h, data);
    dir.push(d);
    off += h.length + data.length;
  }
  const dirLen = dir.reduce((s, d) => s + d.length, 0);
  const e = new Uint8Array(22);
  put32(e, 0, 0x06054b50); put16(e, 8, dir.length); put16(e, 10, dir.length);
  put32(e, 12, dirLen); put32(e, 16, off);
  const all = [...parts, ...dir, e], out = new Uint8Array(all.reduce((s, a) => s + a.length, 0));
  let o = 0;
  for (const a of all) { out.set(a, o); o += a.length; }
  return out;
}

// ---- packages

function parseIni(text) {
  const out = {};
  let sec = null;
  for (const line of text.split(/\r?\n/)) {
    const t = line.trim();
    if (!t || t.startsWith(';') || t.startsWith('#')) continue;
    const m = t.match(/^\[(.+)\]$/);
    if (m) { sec = out[m[1]] = {}; continue; }
    const kv = t.match(/^([^=]+)=(.*)$/);
    if (kv && sec) sec[kv[1].trim()] = kv[2].trim();
  }
  return out;
}

/**
 * The package in a zip: { ctrl, images: [{ id, name, body }], ini }, images in the order they
 * are sent. Throws if a file is missing or an image file is not packets.
 */
export async function readPackage(buf) {
  const files = await readZip(buf);
  const ctrl = files['ota/ctrl_packet.bin'];
  if (!ctrl) throw new Error('ota/ctrl_packet.bin missing');
  const images = IMAGE_FILES.filter((f) => files[f.name]).map((f) => ({ ...f, body: files[f.name] }));
  if (!images.length) throw new Error('no image in the package');
  for (const i of images) checkPackets(i.name, i.body);
  const ini = files['ota/ota.ini'] ? parseIni(new TextDecoder().decode(files['ota/ota.ini'])) : {};
  return { ctrl, images, ini };
}

// The bytes of an image, its packets' headers taken out
export function imageData(body) {
  const out = [];
  for (let off = 0; off < body.length; off += PACKET_DATA + PACKET_HEAD)
    out.push(body.subarray(off + PACKET_HEAD, Math.min(off + PACKET_DATA + PACKET_HEAD, body.length)));
  const d = new Uint8Array(out.reduce((s, a) => s + a.length, 0));
  let o = 0;
  for (const a of out) { d.set(a, o); o += a.length; }
  return d;
}

function checkPackets(name, body) {
  const step = PACKET_DATA + PACKET_HEAD;
  for (let off = 0, k = 0; off < body.length; off += step, k++) {
    if (body.length - off <= PACKET_HEAD || u32(body, off + 32) !== k * PACKET_DATA)
      throw new Error(`${name}: packet ${k + 1} is not one`);
  }
}

/*
 * A main program's first words, past the first packet's head: the stack in SRAM, or in PSRAM's
 * data alias at 0x60000000 as Janus's programs have it, and the reset vector at 0x10000000 and
 * up, where the bootloader runs it in PSRAM. Catches a file that is no image for the watch
 * before it is sent.
 */
export function checkHcpu(body) {
  if (body.length < PACKET_HEAD + 8) return { ok: false, why: 'too small' };
  const sp = u32(body, PACKET_HEAD), reset = u32(body, PACKET_HEAD + 4);
  const ok = (reset & 0xff000000) === 0x10000000 &&
    ((sp & 0xff000000) === 0x20000000 || (sp & 0xff000000) === 0x60000000);
  return {
    ok, sp: '0x' + sp.toString(16), reset: '0x' + reset.toString(16),
    why: ok ? '' : 'not linked for the watch (stack not in 0x20xxxxxx or 0x60xxxxxx, or reset ' +
      'not in 0x10xxxxxx)',
  };
}

/*
 * /sys in pages, as JBM takes it (jbm/jobs/install/sparse.h): a head of magic "JSP1", the
 * image's length, the page size and 0; a record of each page that is not all 0xff, its offset and
 * its bytes, those the image has of its last page; and 0xffffffff. Pages of 0xff, wherever they
 * are, are not sent: JBM erases the whole image's range first.
 */
export const SPARSE_MAGIC = 0x3150534a;
export const SPARSE_END = 0xffffffff;

export function sparse(data, page = PACKET_DATA) {
  const keep = [];
  for (let off = 0; off < data.length; off += page) {
    const p = data.subarray(off, Math.min(off + page, data.length));
    if (p.some((b) => b !== 0xff)) keep.push(off);
  }
  const size = (off) => Math.min(page, data.length - off);
  const out = new Uint8Array(16 + keep.reduce((s, off) => s + 4 + size(off), 0) + 4);
  put32(out, 0, SPARSE_MAGIC); put32(out, 4, data.length); put32(out, 8, page);
  let o = 16;
  for (const off of keep) {
    put32(out, o, off);
    out.set(data.subarray(off, off + size(off)), o + 4);
    o += 4 + size(off);
  }
  put32(out, o, SPARSE_END);
  return out;
}

// The image again from its form: { data, pages } with the pages sent; throws on a broken form
export function unsparse(form) {
  if (form.length < 20 || u32(form, 0) !== SPARSE_MAGIC || u32(form, 12) !== 0)
    throw new Error('not /sys in pages');
  const len = u32(form, 4), page = u32(form, 8), data = new Uint8Array(len).fill(0xff);
  if (!page) throw new Error('not /sys in pages');
  let o = 16, next = 0, pages = 0;
  for (;;) {
    if (o + 4 > form.length) throw new Error('/sys in pages cut short');
    const off = u32(form, o);
    o += 4;
    if (off === SPARSE_END) break;
    if (off % page || off < next || off >= len) throw new Error(`a page at ${off} out of place`);
    const n = Math.min(page, len - off);
    data.set(form.subarray(o, o + n), off);
    o += n;
    next = off + page;
    pages++;
  }
  if (o !== form.length) throw new Error('bytes past the end of /sys in pages');
  return { data, pages, page };
}

// The control packet's versions, those of the stock 3.02 package
export const STOCK_VERSIONS = { dfuId: 1, hw: 0x33, sdk: 0x1b59, fw: 0x000f4629 };

/**
 * Make a package (node only).
 *
 * @param images    [{ id, data: Uint8Array }]
 * @param keys      { root: 32 bytes, sigHash: 32 bytes, privateKey: PEM text }: SiFli's sifli02
 * @param versions  as STOCK_VERSIONS
 * @param spoil     for tests only: signedContent(content) and signedImage(id, data) give what
 *                  is signed in place of the content and an image
 * @param model     the watch the images are for, a key of watches.js; '' to say none
 * @return the zip's files, by name
 */
export async function makePackage(images, keys, versions = STOCK_VERSIONS, spoil = {}, model = '') {
  const crypto = await import('node:crypto');
  const sha256 = (d) => new Uint8Array(crypto.createHash('sha256').update(d).digest());
  const key = crypto.createPrivateKey(keys.privateKey);
  const sign = (d) => new Uint8Array(crypto.sign('sha256', d, { key, padding: crypto.constants.RSA_PKCS1_PADDING }));

  const n = images.length;
  if (!n || n > 4) throw new Error('a package has 1 to 4 images');
  for (const img of images) if (!img.data.length) throw new Error(`image ${img.id} is empty`);
  const content = new Uint8Array(50 + 263 * n);
  content[0] = versions.dfuId;
  put32(content, 1, versions.hw); put32(content, 5, versions.sdk); put32(content, 9, versions.fw);
  // 32 bytes of image key stay 0: for images kept encrypted, which ours are not
  put16(content, 45, 3 + 263 * n);
  put16(content, 47, PACKET_DATA);
  content[49] = n;
  images.forEach((img, i) => {
    const e = 50 + 263 * i;
    content.set(sign(spoil.signedImage ? spoil.signedImage(img.id, img.data) : img.data), e);
    put32(content, e + 256, img.data.length);
    put16(content, e + 260, 0);
    content[e + 262] = img.id;
  });

  const iv = new Uint8Array(16);
  iv.set(keys.sigHash.subarray(0, 8));
  const c = crypto.createCipheriv('aes-256-ctr', keys.root, iv);
  const enc = new Uint8Array(Buffer.concat([c.update(content), c.final()]));
  const ctrl = new Uint8Array(32 + enc.length + 256);
  ctrl.set(sha256(content), 0);
  ctrl.set(enc, 32);
  ctrl.set(sign(spoil.signedContent ? spoil.signedContent(content.slice()) : content), 32 + enc.length);

  const files = { 'ota/ctrl_packet.bin': ctrl };
  for (const img of images) {
    const f = IMAGE_FILES.find((x) => x.id === img.id);
    if (!f) throw new Error(`no file name for image ${img.id}`);
    files[f.name] = packets(img.data, sha256);
  }
  files['ota/ota.ini'] = new TextEncoder().encode('[common]\ncpu_mode=SF525\nflash_type=nand\nis_include_all_bin=0\n' +
    (model ? `[janus]\nmodel=${model}\n` : ''));
  return files;
}

function packets(data, sha256) {
  const count = Math.ceil(data.length / PACKET_DATA);
  const out = new Uint8Array(data.length + count * PACKET_HEAD);
  for (let k = 0, o = 0; k < count; k++) {
    const chunk = data.subarray(k * PACKET_DATA, (k + 1) * PACKET_DATA);
    out.set(sha256(chunk), o);
    put32(out, o + 32, k * PACKET_DATA);
    out.set(chunk, o + PACKET_HEAD);
    o += PACKET_HEAD + chunk.length;
  }
  return out;
}
