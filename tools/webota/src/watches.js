// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watches the page knows, and the partitions of the one connected. The user picks one; the
 * page then checks what the watch itself says against it, by name only: its Bluetooth name on
 * the watch's own firmware, and, from JBM, its take on the model (DEVICE_INFO,
 * dfu/info.c; jbm/watch/model.c), which goes by the watch's own firmware's name of the
 * model, "unknown" for any watch it does not know. The partitions are the watch's own: what the
 * JBM read of the watch's own firmware's partition table, and the boot table in effect. Offsets
 * are from the NAND's start, as the ftab has them less 0x62000000.
 *
 * The Pro Max and the Pro Max+ are the ones known. Any other watch, an Ultra 3 too, is the
 * model the page does not know: nothing checked, JBM deciding what may be done with it (its menu):
 * back it up, run a program from RAM, put the watch's own firmware back.
 */
import { DfuError, Endpoint, ERR, MSG, u16, u32 } from './protocol.js';

// The table's code slots once JBM has taken the watch over: its own two, of 2 MB each
// (boards/hk/hk10promax/hk10promax-layout.dtsi). The first begins where the watch's own slot A
// does: only its size tells the two apart
const SLOT = 0x200000;
const slots = (a, b) => [{ ftab: 4, base: a, size: SLOT }, { ftab: 8, base: b, size: SLOT }];
export const TAKEN_OVER = slots(0x2c0000, 0x4c0000);
// Where a JBM from before 0.0.1 put them. They stay there, and every later one works there as in its own
export const OLD_PLACES = slots(0xa40000, 0xc40000);
const PLACES = [TAKEN_OVER, OLD_PLACES];

export const WATCHES = [
  {
    key: 'hk10promax',
    name: 'HK10 Pro Max',
    // The watch's own firmware's name, with its space at the end
    ble: ['HK10 PRO MAX '],
    peer: 'hk10promax',
    checks: true,
    janus: true,
  },
  {
    key: 'hk10promaxplus',
    name: 'HK10 Pro Max+',
    // The watch's own firmware's name, with its space at the end where it pads one
    ble: ['HK10 PRO MAX+'],
    peer: 'hk10promaxplus',
    checks: true,
    janus: true,
  },
  {
    // The page knows no model: what it is told, it takes, and JBM is the one that
    // decides what may be done with the watch. Nothing of it is checked
    key: 'unsupported',
    name: 'unsupported model',
    ble: [],
    peer: '',
    checks: false,
    janus: false,
  },
];

/*
 * The partitions to back up by name, as the watch has them: those of the watch's own firmware's
 * partition table (askDevice()'s parts), and those of the ftab in effect, by the index
 * SiFli's boot loader gives them; one at the same offset as a partition of the table is that
 * one, by both names (slot B is the watch's own firmware's solution_code_Y). None once JBM
 * has taken the watch over, its slots over the watch's own firmware's, nor where the table was not
 * read: the whole chip only.
 */
const FTAB_NAMES = { 0: 'ftab', 3: 'bootloader', 4: 'slot A', 8: 'slot B' };

export function partsOf(parts, ftab) {
  if (!parts?.length || (ftab?.length && takenOver(ftab))) return [];
  const out = parts.map((p) => ({ name: p.name, base: p.base, size: p.size }));
  const table = ftab?.length ? parseFtab(ftab) : null;
  for (const [i, p] of (table ?? []).entries()) {
    if (!p || !p.size || FTAB_NAMES[i] === undefined) continue;
    const same = out.find((q) => q.base === p.base);
    if (same) same.name = `${FTAB_NAMES[i]} (${same.name})`;
    else out.push({ name: FTAB_NAMES[i], base: p.base, size: p.size });
  }
  return out.sort((x, y) => x.base - y.base);
}

export function watchByKey(key) {
  return WATCHES.find((w) => w.key === key) || null;
}

// The name of the watch a package is for, model as it says it (kind.js), if that is another one
// than watch; '' if it is for watch or does not say, or nothing of watch is checked
export function packageFor(watch, model) {
  if (!model || !watch?.checks || model === watch.key) return '';
  return watchByKey(model)?.name ?? model;
}

// The watch whose original Bluetooth name this is, or null. Chrome on Linux has BlueZ's name,
// trailing spaces taken off ("HK10 PRO MAX" on a Pro Max): compared without them
export function watchByName(name) {
  const bare = name.trimEnd();
  return WATCHES.find((w) => w.ble.some((n) => n.trimEnd() === bare)) || null;
}

/*
 * The partitions of an ftab, the SiFli SDK's struct sec_configuration (boot/include/boot/ftab.h):
 * its magic, then 16 entries of base, size, XIP base and flags. Only the ones on
 * the NAND, with their offset in it; null if the bytes are not a table.
 */
export function parseFtab(b) {
  if (b.length < 4 + 16 * 16 || u32(b, 0) !== 0x53454346) return null;
  const parts = [];
  for (let i = 0; i < 16; i++) {
    const base = u32(b, 4 + 16 * i), size = u32(b, 8 + 16 * i);
    if (base >= 0x62000000 && base < 0x6a000000) parts[i] = { base: base - 0x62000000, size };
  }
  return parts;
}

/*
 * What the watch says against the picked one: { warn: [text], bad: [text] }, bad being a
 * mismatch. Each of the facts may be missing.
 *
 * @param facts  name: its Bluetooth name, checked only if its own firmware's (HK10…); model:
 *               JBM's take, from askDevice()
 */
export function checkWatch(watch, facts) {
  const warn = [], bad = [];

  if (!watch.checks) {
    // A model the page does not know: JBM's own checks stand, and it says which
    warn.push('a model the page does not know: what the watch may be done to is JBM\'s word');
    return { warn, bad };
  }

  if (facts.name !== undefined && facts.name !== null) {
    const other = watchByName(facts.name);
    if (other === watch) {
      // as it should be
    } else if (other) {
      bad.push(`the watch calls itself "${facts.name}", which is the ${other.name}`);
    } else if (facts.name.startsWith('HK10')) {
      // Not JBM's: the watch's own firmware of another HK10, a Pro Max+ or an Ultra 3,
      // which the page has nothing for
      bad.push(`the watch calls itself "${facts.name}", not the ${watch.name}`);
    }
  }
  if (facts.model) {
    const other = watchByKey(facts.model);
    if (facts.model === watch.key) {
      // as it should be
    } else if (other) {
      bad.push(`JBM takes the watch for the ${other.name}`);
    } else if (watch.janus) {
      bad.push(`JBM cannot tell the model ("${facts.model}")`);
    } else {
      warn.push(`JBM cannot tell the model either ("${facts.model}")`);
    }
  }
  return { warn, bad };
}

// Whether an ftab's bytes are of a watch JBM has taken over: both its slots in the table, the two of now or
// the two of before 0.0.1
export function takenOver(ftab) {
  const parts = parseFtab(ftab);
  return !!parts && PLACES.some((two) => two.every((p) => parts[p.ftab]?.base === p.base && parts[p.ftab].size === p.size));
}

/*
 * Whether they are of no watch there can be: a slot where one of JBM's begins, and yet not both of a
 * pair, each in its entry and 2 MB long. JBM writes its two at once, so nobody can say what lies there.
 * The watch's own slot A begins at one of these places too, and is longer
 */
export function strangeTable(ftab) {
  const parts = parseFtab(ftab);
  if (!parts || takenOver(ftab)) return false;
  const stock = parts[4]?.base === TAKEN_OVER[0].base && parts[4].size > SLOT;
  return [4, 8].some((i) => PLACES.flat().some((p) => parts[i]?.base === p.base) && !(i === 4 && stock));
}

const text = (b) => String.fromCharCode(...b.subarray(0, b.indexOf(0) < 0 ? b.length : b.indexOf(0)));

/*
 * Ask JBM or JanusOS what the watch is, telling it the model picked (key, '' for
 * none): { model, version, nandId, ftab, janus, info, nand, ramLoad, gate, moves, vendor, parts }, janus true
 * if JanusOS answered, info the message's version, 2 from a program that takes /sys in pages
 * (dfu/info.c), nand the chip's { pageSize, spareSize, pagesPerBlock, blocks } as its
 * driver reads them, null from JanusOS, a JBM without the chip, or one older than
 * version 4; gate, it takes nothing without the session (session.js), and moves, JBM and JanusOS are
 * two Bluetooth devices; vendor what JBM read of the watch's own firmware, { name, typeId, version },
 * null if nothing or older than version 6, and parts its partition table, [{ name, base, size
 * }], empty if not read. Or null if it does not say (not ready after tries asks, or no answer:
 * the watch's own firmware, or a JBM older than the message).
 */
export async function askDevice(link, key, opts = {}) {
  const ep = new Endpoint(link, { timeoutMs: opts.timeoutMs ?? 3000, log: opts.log });
  const body = new Uint8Array(1 + key.length);
  body[0] = key.length;
  for (let i = 0; i < key.length; i++) body[1 + i] = key.charCodeAt(i);
  for (let n = opts.tries ?? 3; n > 0; n--) {
    let r;
    try {
      r = await ep.request(MSG.DEVICE_INFO, body, MSG.DEVICE_INFO_RSP);
    } catch (e) {
      if (e instanceof DfuError) return null;
      throw e;
    }
    const b = r.body;
    if (u16(b, 0) === ERR.NONE) {
      const idLen = b[60], ftabLen = u16(b, 70), info = u16(b, 2);
      // The chip's geometry from version 4, none where the program does not read the chip
      const nand = info >= 4 && b.length >= 348 && u32(b, 344) !== 0 ? {
        pageSize: u32(b, 332), spareSize: u32(b, 336), pagesPerBlock: u32(b, 340), blocks: u32(b, 344),
      } : null;
      // What the program takes, from version 5: bit 0 a program to load into RAM
      const flags = info >= 5 && b.length >= 349 ? b[348] : 0;
      // From version 6 the whole version, and what JBM read of the watch's own firmware
      const v6 = info >= 6 && b.length >= 962;
      const vendor = v6 && b[397] ? {
        name: text(b.subarray(397, 429)), typeId: u32(b, 429), version: text(b.subarray(433, 449)),
      } : null;
      const parts = [];
      for (let i = 0; v6 && i < Math.min(b[449], 16); i++) {
        const at = 450 + 32 * i;
        parts.push({ name: text(b.subarray(at, at + 24)), base: u32(b, at + 24), size: u32(b, at + 28) });
      }
      return {
        model: text(b.subarray(4, 28)), version: text(v6 ? b.subarray(349, 397) : b.subarray(28, 60)), info,
        nandId: b.slice(61, 61 + idLen), ftab: b.slice(72, 72 + ftabLen),
        // The program answering: JBM, or JanusOS (dfu/info.c)
        janus: b[69] === 1, nand, ramLoad: !!(flags & 1), resources: !!(flags & 2),
        gate: !!(flags & 4), moves: !!(flags & 8), vendor, parts,
      };
    }
    await new Promise((res) => setTimeout(res, opts.pollMs ?? 500));
  }
  return null;
}
