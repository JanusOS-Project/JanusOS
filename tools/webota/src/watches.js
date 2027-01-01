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
 * The Pro Max, the Pro Max+ and the ULTRA3 are the ones known. Each has a JBM and a JanusOS of its own:
 * the ULTRA3's panel is another one than the others', and stays dark with their programs. Any other
 * watch is the model the page does not know: nothing checked, JBM deciding what may be done with it (its
 * menu): back it up, run a program from RAM, put the watch's own firmware back.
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
    key: 'hk10ultra3',
    name: 'HK10 ULTRA3',
    // The watch's own firmware's name, without a space at its end
    ble: ['HK10 ULTRA3'],
    peer: 'hk10ultra3',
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

/*
 * The watch that answers, by its own word, null if it says none the page knows. What its own firmware is
 * called comes first, as JBM read it or as its Bluetooth name: a JBM from before a watch was known has that
 * right too. Then what the program takes the watch for, which for a JanusOS is the one it was built for
 */
export function watchOf(facts) {
  const own = watchByName(facts.vendor?.name || facts.name || '');
  return own ?? WATCHES.find((w) => w.checks && w.key === facts.model) ?? null;
}

/*
 * Why a package does not go to the watch, model the one it says it is for (kind.js), or '' if it does. The
 * programs of one watch are none for another, and so a package that does not say whose it is goes to none
 * the page knows. The watch is the one that answers, whatever was picked, or the one picked where it does
 * not say. One the page does not know takes any package, as JBM has it
 */
export function packageWhy(watch, model, facts = {}) {
  const is = watchOf(facts) ?? (watch?.checks ? watch : null);
  if (!is || model === is.key) return '';
  if (!model) return `This package does not say which watch it is for: make it again with --model ${is.key}`;
  return `This package is for another watch, the ${watchByKey(model)?.name ?? model}`;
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
 *               JBM's take, or the watch a JanusOS was built for, program 'janus' then; vendor: what
 *               JBM read of the watch's own firmware; the last three from askDevice()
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
      // Not JBM's: the watch's own firmware of another HK10, which the page has nothing for
      bad.push(`the watch calls itself "${facts.name}", not the ${watch.name}`);
    }
  }
  if (facts.model) {
    const other = watchByKey(facts.model);
    // What the watch's own firmware is called, where JBM does not know the watch by it
    const name = facts.vendor?.name?.trimEnd(), own = name ? watchByName(name) : null;
    if (facts.model === watch.key) {
      // as it should be
    } else if (other) {
      bad.push(facts.program === 'janus' ? `this JanusOS is made for the ${other.name}` : `JBM takes the watch for the ${other.name}`);
    } else if (name && own !== watch) {
      bad.push(own ? `the watch's own firmware is the ${own.name}'s` : `the watch's own firmware calls itself "${name}", not the ${watch.name}`);
    } else if (own && !takenOver(facts.ftab ?? new Uint8Array(0))) {
      // The watch picked, with a JBM for another or from before this one was known: no mismatch. What JBM does on
      // a watch it does not know it may be asked for, the stock firmware back above all. One it took over it knows
      warn.push(`JBM does not know the watch ("${facts.model}") and installs nothing on it. It may not be the JBM for the ${watch.name}: ` +
        'then put the stock firmware back, and install that one');
    } else {
      bad.push(`JBM cannot tell the model ("${facts.model}")`);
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
