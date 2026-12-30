// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The report of the power diary on the page: the days, to pick one of, what is worth a look on that
 * day, a card for each question the report answers, and the comparison of two versions. It builds
 * elements and sets their text, never HTML: the names of apps and threads are the watch's. The
 * numbers and sentences are usage-report.js's, the same usage.mjs prints; the chart has its table.
 */
import { LOW_DEEP, compare, dayName, hourText, lowestHour, outline, report, share, versionPart } from './usage-report.js';
import { duration, shortfalls } from './usage.js';

let doc;

// An element with a class and what is in it: elements, and anything else as text
function el(tag, cls, ...inside) {
  const e = doc.createElement(tag);
  if (cls) e.className = cls;
  for (const x of inside.flat()) if (x !== null && x !== undefined && x !== '') e.append(x.nodeType ? x : String(x));
  return e;
}

// A table of cells: strings, or elements. Numbers go to the right, in every column but those in
// text, the last of which takes the room that is left
function table(head, rows, text = [0]) {
  const row = (tag, cells) => el('tr', '', cells.map((c, i) => {
    const e = el(tag, i === text.at(-1) ? 'wide' : text.includes(i) ? '' : 'num', c);
    if (tag === 'th') e.scope = 'col';
    return e;
  }));
  return el('table', 'use', el('thead', '', row('th', head)), el('tbody', '', rows.map((r) => row('td', r))));
}

// A name with its share of the whole as a bar under it. The number stands in a column of its own
function named(name, part) {
  const fill = el('i');
  fill.style.width = `${Math.min(Math.max(part, 0), 1) * 100}%`;
  const track = el('div', 'meter', fill);
  track.setAttribute('aria-hidden', 'true');
  return el('div', 'named', name, track);
}

const folded = (title, ...inside) => el('details', '', el('summary', '', title), inside);
const tile = (t) => el('div', 'tile', el('div', 'label', t.label), el('div', 'value', t.value), el('div', 'note', t.note));
const button = (name, here, onclick) => {
  const b = el('button', `ghost small${here ? ' here' : ''}`, name);
  b.setAttribute('aria-pressed', String(here));
  b.onclick = onclick;
  return b;
};

// ---- the hours of the day

const KINDS = [['fine', `${share(LOW_DEEP)} or more`], ['low', `low, under ${share(LOW_DEEP)}`], ['short', 'too little dark to judge']];

// What tells a low hour without its colour: the same mark over its column and in the legend
const mark = (state) => (state === 'low' ? el('span', 'mark', '!') : null);

/*
 * The share of the dark in deep sleep in each hour as columns, the reading of one hour above them:
 * the one under the pointer or picked with the arrow keys, the lowest one else. A tap picks as well,
 * as there is no pointer on a phone.
 */
function hourChart(clock) {
  const lowest = lowestHour(clock);
  const reading = el('p', 'reading');
  reading.setAttribute('aria-live', 'polite');
  const columns = clock.map((c) => {
    const bar = el('i');
    bar.style.height = `${(c?.deep.share ?? 0) * 100}%`;
    return el('div', `col ${c?.state ?? 'none'}`, mark(c?.state), bar);
  });
  let at = null;
  const show = (h) => {
    if (at !== null) columns[at].classList.remove('at');
    at = h;
    if (h !== null) columns[h].classList.add('at');
    reading.textContent = h !== null ? hourText(clock[h], h) : lowest === null ? 'No hour had enough dark to judge it.' : `The lowest, ${hourText(clock[lowest], lowest)}`;
  };
  const line = (v, cls) => {
    const t = el('div', cls, el('span', '', share(v)));
    t.style.bottom = `${v * 100}%`;
    return t;
  };
  const plot = el('div', 'plot', line(1, 'tick'), line(0.5, 'tick'), el('div', 'cols', columns), line(LOW_DEEP, 'limit'));
  plot.tabIndex = 0;
  plot.setAttribute('role', 'group');
  plot.setAttribute('aria-label', 'Share of the dark in deep sleep in each hour of the day. The arrow keys go through the hours; the table below has them all.');
  const pick = (e) => {
    const box = plot.getBoundingClientRect();
    show(Math.min(23, Math.max(0, Math.floor(((e.clientX - box.left) * 24) / box.width))));
  };
  plot.addEventListener('pointermove', pick);
  plot.addEventListener('pointerdown', pick);
  // A finger lifted leaves its hour picked
  plot.addEventListener('pointerleave', (e) => { if (e.pointerType === 'mouse') show(null); });
  plot.addEventListener('blur', () => show(null));
  plot.addEventListener('keydown', (e) => {
    const step = { ArrowLeft: -1, ArrowRight: 1 }[e.key];
    if (!step) return;
    e.preventDefault();
    show(at === null ? lowest ?? 0 : (at + step + 24) % 24);
  });
  show(null);
  const kinds = KINDS.filter(([state]) => clock.some((c) => c?.state === state));
  return [el('p', 'note', 'Share of the dark in deep sleep, in each hour'), reading,
    kinds.length > 1 ? el('div', 'legend', kinds.map(([state, name]) => el('span', state, mark(state), el('i'), name))) : null, plot,
    el('div', 'hoursx', [0, 6, 12, 18].map((h) => el('span', '', `${String(h).padStart(2, '0')}:00`)))].filter(Boolean);
}

// ---- a part of the report

function tableOf(t) {
  return table(t.head, t.parts ? t.rows.map((r, i) => [named(r[0], t.parts[i]), ...r.slice(1)]) : t.rows, t.text);
}

function blockOf(b) {
  if (b.chart) return [...hourChart(b.chart), folded(b.table.title, tableOf(b.table))];
  if (b.table) return [b.table.title ? el('h3', '', b.table.title) : null, tableOf(b.table)];
  if (b.item) return [el('p', 'item', el('strong', '', b.item.title), b.item.lines.map((l) => el('span', '', l)))];
  if (b.warn) return [el('p', 'warn', b.warn)];
  return [el('p', b.note ? 'note after' : 'after', b.note ?? b.text)];
}

const cardOf = (part) => el('div', 'card usage', el('h2', '', part.title), part.blocks.flatMap(blockOf));

// The days, the latest first, each with a button that shows it
function daysCard(days, chosen, onPick) {
  return el('div', 'card usage', el('h2', '', 'Days'),
    table(['', 'Battery fall', 'Lit', 'Deep sleep'], [...days].reverse().map((x) => [
      button(x.day === null ? dayName(null) : dayName(x.day, false), x === chosen, () => onPick(x.day)),
      x.battery.fall === null ? '–' : `${x.battery.fall}%`, duration(x.lit_ms), share(x.deep.share)])),
    el('p', 'note after', 'The battery\'s fall is while on the battery alone. Deep sleep is its share of the dark.'));
}

function dayCard(day) {
  return el('div', 'card usage', el('h2', '', day.title), el('p', 'note', day.note), el('div', 'tiles', day.tiles.map(tile)),
    el('h3', '', 'Worth a look'), day.findings.length ? el('ul', 'findings', day.findings.map((t) => el('li', '', t))) : el('p', 'after', 'Nothing stands out on this day.'));
}

/*
 * The comparison of two versions, the last two at first. Where there are more, a click on one takes
 * it for the older or the newer of the two
 */
function versionsCard(d, first) {
  const card = el('div', 'card usage');
  const show = (v, focus) => {
    const part = versionPart(v);
    const pick = (role, name) => () => show(compare([d], { before: v.before?.name, now: v.now?.name, [role]: name }), `${role} ${name}`);
    const row = (role, title) => el('div', 'row pick', el('span', 'note', title), v.versions.map((x) => {
      const b = button(x.name, x === v[role], pick(role, x.name));
      if (focus === `${role} ${x.name}`) b.className += ' picked';
      return b;
    }));
    card.replaceChildren(el('h2', '', part.title), ...(v.versions.length > 2 ? [row('before', 'Before'), row('now', 'Now')] : []), ...part.blocks.flatMap(blockOf).filter(Boolean));
    // The buttons are made anew: the one pressed keeps the keyboard's focus
    card.querySelector('button.picked')?.focus();
  };
  show(first);
  return card;
}

/**
 * Show a diary in root, in place of what was there.
 *
 * @param root  the element to fill
 * @param d     the diary (usage.js)
 * @param day   the local day to show, as "2026-12-21"; the latest one if it has no such day
 */
export function showUsageReport(root, d, day) {
  doc = root.ownerDocument;
  const r = report(d);
  const chosen = r.days.find((x) => x.day === day) ?? r.days.at(-1);
  const pick = (x) => {
    showUsageReport(root, d, x);
    root.querySelector('button.here').focus();
  };
  const warn = shortfalls(d);
  if (r.orphans) warn.push(`${r.orphans} rows are of hours that did not come, and are left out.`);
  const about = warn.length ? [el('div', 'card usage', el('h2', '', 'About this reading'), el('div', 'checks', warn.map((t) => el('div', 'warn', t))))] : [];
  if (!chosen) {
    root.replaceChildren(...about, el('div', 'card empty', el('b', '', 'No hour is recorded yet'), 'The diary has just begun.'));
    return;
  }
  const o = outline(d, chosen);
  const work = o.parts.filter((p) => p.key === 'work'), others = o.parts.filter((p) => p.key !== 'work');
  // The comparison is of the whole diary, and stands where its question does
  root.replaceChildren(...about, daysCard(r.days, chosen, pick), dayCard(o), ...others.map(cardOf),
    ...(r.versions.versions.length > 1 ? [versionsCard(d, r.versions)] : []), ...work.map(cardOf),
    ...(o.detail.blocks.length ? [el('div', 'card usage', el('h2', '', o.detail.title), o.detail.blocks.map((b) => folded(b.table.title, tableOf(b.table))))] : []));
}
