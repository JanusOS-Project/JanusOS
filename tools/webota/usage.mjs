#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The web page's report of the power diary as text, from diaries the page saved as JSON.
 *
 *   usage.mjs SAVED.json [DAY]                    the days, or DAY alone, as 2026-12-21; then the
 *                                                 last version against the one before, if it has two
 *   usage.mjs --compare OLD.json NEW.json         the versions in both: the last against the one
 *             [--before VERSION] [--now VERSION]  before, or the ones named
 *
 * Exits 1 if a file is no diary, or has no such day or version, and 2 for a wrong command line.
 */
import { readFileSync } from 'node:fs';
import { parseArgs } from 'node:util';

import { compare, outline, report, versionPart } from './src/usage-report.js';
import { loadUsage, shortfalls } from './src/usage.js';

const WIDTH = 100;

// A sentence in lines of at most WIDTH, the first after lead, the others as far in
function wrap(text, lead = '  ') {
  const lines = [];
  let line = lead;
  for (const word of text.split(' ')) {
    if (line.length > lead.length && line.length + word.length >= WIDTH) {
      lines.push(line);
      line = ' '.repeat(lead.length);
    }
    line += line.length > lead.length ? ` ${word}` : word;
  }
  return [...lines, line];
}

// Rows of cells under a title: numbers, to the right, but for the columns in text. The last one, if
// it is text, is wrapped
function tableText({ title, head, rows, text }) {
  const all = [head, ...rows];
  const wide = head.map((_, i) => Math.max(...all.map((r) => r[i].length)));
  const prose = text.at(-1) === head.length - 1 && head.length > 1;
  const line = (r) => {
    const cells = r.map((c, i) => (text.includes(i) ? c.padEnd(wide[i]) : c.padStart(wide[i])));
    if (!prose) return [`  ${cells.join('  ')}`];
    return wrap(r.at(-1), `  ${cells.slice(0, -1).join('  ')}  `);
  };
  return ['', ...(title ? [`  ${title}`] : []), ...all.flatMap(line).map((l) => l.trimEnd()).filter(Boolean)];
}

function blockText(b) {
  if (b.table) return tableText(b.table);
  if (b.item) return ['', `  ${b.item.title}`, ...b.item.lines.flatMap((l) => wrap(l, '    '))];
  if (b.warn) return wrap(b.warn, '! ');
  return wrap(b.note ?? b.text);
}

const partText = (part) => ['', part.title, ...part.blocks.flatMap(blockText)];

function dayText(d, day) {
  const o = outline(d, day);
  const wide = Math.max(...o.tiles.map((t) => t.label.length));
  return [`${o.title}, ${o.note}`, ...o.tiles.map((t) => `  ${t.label.padEnd(wide)}  ${t.value}, ${t.note}`),
    '', 'Worth a look', ...(o.findings.length ? o.findings.flatMap((t) => wrap(t, '  - ')) : ['  Nothing stands out on this day.']),
    ...[...o.parts, o.detail].flatMap(partText)];
}

const RULE = ['', '-'.repeat(WIDTH)];
const readText = (d) => [`Power diary read ${d.read ?? 'at an unknown time'}, session ${d.summary.session ?? 'unknown'}`, ...shortfalls(d).flatMap((t) => wrap(t, '! '))];

export function reportText(d, only) {
  const r = report(d);
  const days = only ? r.days.filter((x) => x.day === only) : r.days;
  if (only && !days.length) throw new Error(`the diary has no ${only}`);
  const out = [...readText(d), ...wrap('Times and counts are the watch\'s own. They are no measure of energy, which it cannot tell.', '')];
  if (r.orphans) out.push(`! ${r.orphans} rows are of hours that did not come, and are left out.`);
  if (!days.length) out.push('', 'No hour is recorded yet.');
  for (const x of days) out.push(...RULE, ...dayText(d, x));
  if (r.versions.versions.length > 1) out.push(...RULE, ...partText(versionPart(r.versions)).slice(1));
  return `${out.join('\n')}\n`;
}

export function compareText(diaries, opts) {
  return `${[...diaries.flatMap(readText), ...partText(versionPart(compare(diaries, opts)))].join('\n')}\n`;
}

function usage() {
  console.error('usage: usage.mjs SAVED.json [DAY]\n       usage.mjs --compare OLD.json NEW.json [--before VERSION] [--now VERSION]');
  process.exit(2);
}

function main() {
  let args;
  try {
    args = parseArgs({ allowPositionals: true, options: { compare: { type: 'boolean' }, before: { type: 'string' }, now: { type: 'string' } } });
  } catch (e) {
    console.error(`usage.mjs: ${e.message}`);
    usage();
  }
  const { values: { compare: comparing, ...opts }, positionals: files } = args;
  if (comparing ? !files.length : files.length < 1 || files.length > 2 || opts.before || opts.now) usage();
  const load = (file) => {
    try {
      return loadUsage(readFileSync(file, 'utf8'));
    } catch (e) {
      throw new Error(`${file}: ${e.message}`);
    }
  };
  try {
    process.stdout.write(comparing ? compareText(files.map(load), opts) : reportText(load(files[0]), files[1]));
  } catch (e) {
    console.error(`usage.mjs: ${e.message}`);
    process.exit(1);
  }
}

if (import.meta.main ?? process.argv[1] === new URL(import.meta.url).pathname) main();
