// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a package is, from what it holds, for the page to offer it only where it goes: the
 * images' ids (protocol.js IMG), and, for a main program, which program it is, by the name and
 * version it carries in its bytes, as each prints them at its start: "Janus Boot Manager 0.2" (the
 * JBM's DEVICE_INFO version, jbm/start/wake.c) or "JanusOS 0.2" (main/).
 *
 *   stock      JBM as a main program: for an update of the watch's own firmware
 *   JBM  JBM's own update (mkpkg.mjs --jbm): for JBM
 *   janus      JanusOS and /sys (--hcpu with --res): installed by JBM
 *   code       JanusOS's program alone (--hcpu): installed by JBM, over the /sys there
 *   ram        a program run from RAM (--ram): for JBM's menu, but an old JBM's
 */
import { IMG } from './protocol.js';
import { imageData } from './package.js';

export const KIND = {
  stock: 'JBM, for the stock firmware',
  jbm: "JBM's own update",
  janus: 'JanusOS and /sys',
  code: "JanusOS's program alone",
  ram: 'a program to run from RAM',
};

// "<name> <version>" in data, the version up to its NUL: the first of them, or null
function named(data, name) {
  const pat = new TextEncoder().encode(`${name} `);
  outer: for (let i = 0; i + pat.length < data.length; i++) {
    for (let k = 0; k < pat.length; k++) if (data[i + k] !== pat[k]) continue outer;
    let end = i + pat.length;
    while (end < data.length && end - i < 64 && data[end] >= 0x20 && data[end] < 0x7f) end++;
    const v = String.fromCharCode(...data.subarray(i + pat.length, end));
    // A version starts with a digit: "Janus Boot Manager %s" and the like are not one
    if (data[end] === 0 && /^[0-9]/.test(v)) return v;
  }
  return null;
}

// Which of the two programs a main program's bytes are, { program, version }, each null if neither
export function programIn(data) {
  const jbm = named(data, 'Janus Boot Manager');
  if (jbm) return { program: 'jbm', version: jbm };
  const janus = named(data, 'JanusOS');
  return janus ? { program: 'janus', version: janus } : { program: null, version: null };
}

/*
 * The package's { kind, version, program, model }, kind one of KIND's keys or null for one the page
 * does not know, version the program's as it carries it, null if not found, and model the watch it
 * says it is for, a key of watches.js, null if it does not say
 */
export function packageKind(pkg) {
  return { ...programKind(pkg), model: pkg.ini?.janus?.model ?? null };
}

function programKind(pkg) {
  const ids = pkg.images.map((i) => i.id);
  const one = (id) => pkg.images.find((i) => i.id === id);
  const prog = (img) => programIn(imageData(img.body));
  if (ids.length === 1 && ids[0] === IMG.JBM) {
    // JBM's own update must be a JBM: it replaces the one that takes the rest
    const p = prog(one(IMG.JBM));
    return { kind: p.program === 'jbm' ? 'jbm' : null, ...p };
  }
  if (ids.length === 1 && ids[0] === IMG.RAM) return { kind: 'ram', ...prog(one(IMG.RAM)) };
  const hcpu = one(IMG.HCPU);
  if (!hcpu) return { kind: null, program: null, version: null };
  const p = prog(hcpu);
  const sys = ids.includes(IMG.RES) || ids.includes(IMG.SYS_SPARSE);
  if (p.program === 'jbm') return { kind: sys || ids.length > 1 ? null : 'stock', ...p };
  if (p.program === 'janus') return { kind: sys ? 'janus' : ids.length === 1 ? 'code' : null, ...p };
  return { kind: null, ...p };
}
