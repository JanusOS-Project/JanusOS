// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the power diary says (docs/architecture/power-usage.md): every sum, limit and sentence of
 * the report, and the comparison of two versions. The page and usage.mjs only show it.
 *
 * It tells times, counts and the battery's percentage, as the watch recorded them. It has no
 * energy: the watch cannot measure any, and a time is never given as a share of the battery. A
 * cause is told only where the watch recorded one. What a version did not record is said, and
 * is no 0.
 */
import { END, FLAG, OTHER, darkMs, duration, eventText, groupDays, inputs, litBy, localDay, localHour, nameOf, owes, placed, wakeSource } from './usage.js';

// ---- the limits: all that the report judges by

// A lower share of the dark in deep sleep is low. The watch had 99.5 percent of it while not
// connected, and 93 percent in an hour with 16 percent of it connected.
export const LOW_DEEP = 0.9;
// The least dark an hour is judged by: in less of it a single sync decides the share
export const LEAST_DARK_MS = 600000;
// More wakes than this of no known cause could turn the order of the known ones around
export const MUCH_UNKNOWN = 1 / 3;
// The clock alone wakes the watch 60 times an hour: fewer wakes than that say nothing in shares
export const LEAST_WAKES = 60;
// A source that wakes the watch twice as often as the clock does, in an hour of dark
export const OFTEN_WAKES = 120;
// What one input can account for. The timeout is 10 s unless the user sets another, and a finger
// held or a crown turned is one input for as long as it goes on.
export const INPUT_KEEPS_MS = 30000;
// Lit for so long after the last input: six times that timeout
export const LONG_IDLE_MS = 60000;
// Lit for longer after the last input than before it
export const MOST_IDLE_LIT = 0.5;
// Fewer raises than this without an input light the screen for under two minutes a day
export const MANY_UNUSED = 10;
// The least time in front, or lit, whose figures say something: less is a visit or two
export const LEAST_FRONT_MS = 300000;
// The CPU awake for so much of the time in front: twice what the watch face and a page in use had
// on the watch, a fifth to a quarter
export const BUSY_FRONT = 0.5;

// Of two versions. A record of less than half an hour is mostly what began or ended it.
export const LEAST_RECORD_MS = 1800000;
// Standby: a screen lit for longer shows in every other figure
export const STANDBY_LIT = 0.01;
// Not connected, or connected all the time, but for this part: what is between is neither
export const APART_CONNECTED = 0.05;
// The quartiles of fewer values than this are little more than the values themselves
export const LEAST_RECORDS = 4;
// Quiet hours can be so alike that any change parts them. One of less than a tenth is not told; of
// deep sleep, where what is left of the dark counts, one of less than half a percent of the dark.
export const LEAST_CHANGE = 0.1;
export const LEAST_DEEP_CHANGE = 0.005;
// The battery is told in whole percents, so a fall below 5 is known to no better than a fifth, and
// in less than a night it depends on where the gauge began
export const LEAST_BATTERY_MS = 8 * 3600000;
export const LEAST_FALL = 5;
// Days are comparable if their lit shares are within a quarter of each other and their brightness
// within ten points: a larger difference would explain the battery's by itself
export const LIT_APART = 0.25;
export const LIGHT_APART = 10;
// The longest from the end of a record to the start of the next, in seconds, that is a restart
// and not a lost hour
export const RESTART_S = 120;

// How many are shown: a list that is read, not searched. The rest is said, or folded.
export const FINDINGS = 5, LONGEST = 10, TOP_THREADS = 8, MOST_LOW = 8;

// ---- sums

const num = (v) => (Number.isFinite(v) && v > 0 ? v : 0);
const total = (rows, key) => rows.reduce((n, r) => n + num(r[key]), 0);
const isRun = (k) => /^run\d+_ms$/.test(k);
const runMs = (h) => Object.keys(h).filter(isRun).reduce((n, k) => n + num(h[k]), 0);
const allRun = (rows) => rows.reduce((n, h) => n + runMs(h), 0);
const allDark = (rows) => rows.reduce((n, h) => n + darkMs(h), 0);
const connectedMs = (h) => num(h.conn_idle_ms) + num(h.conn_fast_ms);
const part = (x, of) => (of > 0 ? Math.min(x / of, 1) : null);

const WAITS = [
  ['wait_timer_ms', 'the next deadline was too near'],
  ['wait_radio_ms', 'the radio\'s core was at work'],
  ['wait_device_ms', 'a device or a lock held it, which one is not recorded'],
  ['wait_cost_ms', 'going there would have cost more than it saved'],
  ['wait_other_ms', 'no reason recorded'],
];
const WAKES = ['crown', 'lower', 'touch', 'wrist', 'other'];
const cameOn = (rows) => WAKES.reduce((n, k) => n + total(rows, `wake_${k}`), 0);

/*
 * A diary with its rows by hour. has(table, column): whether this version records the column.
 * of(table, hours): the rows of those hours, the hours they came of, and how many hours are left
 * out because their rows are gone: that is no hour in which nothing was.
 */
function open(d) {
  const by = {};
  for (const t of ['apps', 'threads', 'wakes']) by[t] = Map.groupBy(d[t] ?? [], (r) => r.hour);
  const gone = (t, h) => (owes(t, h) && !by[t].has(h.seq)) || d.gaps.some((g) => g.table === t && g.from <= h.seq && h.seq <= g.to);
  const known = new Map();
  return {
    d,
    has: (t, column) => {
      const key = `${t}.${column}`;
      if (!known.has(key)) known.set(key, (d[t] ?? []).every((r) => Number.isFinite(r[column])));
      return known.get(key);
    },
    of: (t, hours) => {
      const came = hours.filter((h) => !gone(t, h));
      return { hours: came, rows: came.flatMap((h) => by[t].get(h.seq) ?? []), left: hours.length - came.length };
    },
  };
}

const percent = (p) => Number.isFinite(p) && p >= 0 && p <= 100;
const gauged = (h) => percent(h.pct0) && percent(h.pct1) && num(h.mv0) > 0 && num(h.mv1) > 0;
// On the battery alone all through the record, with a clock and a gauge that read
const onBattery = (h) => !num(h.supply_ms) && placed(h) && gauged(h);

/*
 * The stretches on the battery alone, each record after the other without a missing one, of
 * records in the order they were made: { rows, ms, fall in percent }
 */
export function stretches(rows) {
  const out = [];
  let prev = null;
  for (const h of rows) {
    if (!onBattery(h)) {
      prev = null;
      continue;
    }
    const follows = prev && Math.abs(h.utc - (prev.utc + prev.span_ms / 1000)) <= RESTART_S && h.pct0 <= prev.pct1 + 1;
    if (!follows) out.push({ rows: [] });
    out.at(-1).rows.push(h);
    prev = h;
  }
  for (const s of out) Object.assign(s, { ms: total(s.rows, 'span_ms'), fall: s.rows[0].pct0 - s.rows.at(-1).pct1 });
  return out;
}

// The threads of some hours by their cycles; dark is those with the screen dark, null if not recorded
function threadsOf(o, hours) {
  const t = o.of('threads', hours);
  const told = o.has('threads', 'dark_kcycles');
  const sums = new Map();
  for (const r of t.rows) {
    const x = sums.get(r.thread) ?? { name: nameOf(o.d, 'thread', r.thread), kcycles: 0, dark: told ? 0 : null };
    x.kcycles += num(r.kcycles);
    if (told) x.dark += num(r.dark_kcycles);
    sums.set(r.thread, x);
  }
  const rows = [...sums.values()].sort((a, b) => b.kcycles - a.kcycles || (a.name < b.name ? -1 : 1));
  const all = total(rows, 'kcycles');
  for (const x of rows) x.share = part(x.kcycles, all) ?? 0;
  return { list: rows, left: t.left, told };
}

/*
 * The apps of some hours, those that had the CPU awake the longest first. own is the thread with
 * the app's name, which is the app's code alone: { share of the cycles of all threads, dark, the
 * part of its own with the screen dark }; null for an app without one. An app whose thread ran but
 * which was never in front is there too, with no visit. rest is the CPU's time awake with none of
 * them in front, so that they and the rest are all of it.
 */
function appsOf(o, hours, threads) {
  const { d } = o;
  const a = o.of('apps', hours);
  const sums = new Map();
  const row = (id) => {
    if (!sums.has(id)) sums.set(id, { name: nameOf(d, 'app', id), visits: 0, lit_ms: 0, run_ms: 0, frames: 0, gpu_us: 0, inputs: 0, tail_ms: 0, own: null });
    return sums.get(id);
  };
  for (const r of a.rows) {
    const x = row(r.app);
    for (const k of ['visits', 'lit_ms', 'run_ms', 'frames', 'gpu_us', 'inputs', 'tail_ms']) x[k] += num(r[k]);
  }
  const ids = new Map(Object.entries(d.names.app).filter(([, name]) => name !== OTHER).map(([id, name]) => [name, Number(id)]));
  for (const x of threads.list) if (ids.has(x.name)) row(ids.get(x.name)).own = { share: x.share, dark: x.dark === null ? null : part(x.dark, x.kcycles) };
  const rows = [...sums.values()].sort((x, y) => y.run_ms - x.run_ms || y.lit_ms - x.lit_ms || (x.name < y.name ? -1 : 1));
  const front = total(rows, 'run_ms');
  // The hour under way goes on between the answers, so its apps can be ahead of it
  const all = Math.max(allRun(a.hours), front);
  for (const x of rows) x.share = part(x.run_ms, all) ?? 0;
  return { list: rows, all, rest: all - front, left: a.left, frames: o.has('apps', 'frames'), inputs: o.has('apps', 'inputs'), tail: o.has('apps', 'tail_ms') };
}

// The devicetree nodes whose interrupts have a plain word, without their address, which differs
// from board to board; any other keeps its name
const DEVICES = new Map([['key-crown', 'the crown'], ['key-down', 'the lower key'], ['touch', 'the touch controller'],
  ['accelerometer', 'the motion sensor'], ['charger', 'the charger'], ['bluetooth', 'Bluetooth'],
  // The radio's core sends its messages through it
  ['mailbox', 'Bluetooth']]);

// A source of wakes in words, and whether that is a cause
function sourceText(s) {
  if (!s) return ['Not known: the watch had no room for its name', false];
  if (s.kind === 'wait') return [`${s.name}'s own timed wait`, true];
  if (s.kind === 'irq') return [`Interrupt of ${DEVICES.get(s.name.split('@')[0]) ?? s.name}`, true];
  return [new Map([['timer', 'A timer, whose is not known'], ['several', 'Several at once']]).get(s.name) ?? 'Not known', false];
}

// What woke the CPU in the dark; null if this version does not record it
function wakesOf(o, hours) {
  if (!o.d.wakes) return null;
  const w = o.of('wakes', hours);
  const dark = allDark(w.hours);
  const sums = new Map();
  for (const r of w.rows) {
    const [name, known] = sourceText(wakeSource(o.d, r.source));
    const x = sums.get(name) ?? { name, known, deep: 0, idle: 0 };
    x.deep += num(r.deep);
    x.idle += num(r.idle);
    sums.set(name, x);
  }
  const rows = [...sums.values()].map((x) => ({ ...x, n: x.deep + x.idle })).filter((x) => x.n).sort((a, b) => b.n - a.n || (a.name < b.name ? -1 : 1));
  const all = total(rows, 'n');
  const hourly = (n) => (dark ? (n * 3600000) / dark : 0);
  for (const x of rows) Object.assign(x, { share: part(x.n, all), hourly: hourly(x.n) });
  return { list: rows, all, dark, left: w.left, hourly: hourly(all), unknown: part(total(rows.filter((x) => !x.known), 'n'), all) ?? 0 };
}

/*
 * The deep sleep in the dark of some hours: { told, dark, deep, share, why, awake }. told is
 * whether this version records it. share is null without dark, or if it is not told; why the light
 * waits by their reason, [{ name, ms }]; awake the rest of the dark, in which the CPU ran.
 */
function deepOf(o, hours) {
  const dark = allDark(hours);
  if (!['dark_deep_ms', ...WAITS.map(([k]) => k)].every((k) => o.has('hours', k))) return { told: false, dark, deep: 0, share: null, why: [], awake: 0 };
  const deep = Math.min(total(hours, 'dark_deep_ms'), dark);
  const why = WAITS.map(([k, name]) => ({ name, ms: total(hours, k) })).filter((w) => w.ms > 0).sort((x, y) => y.ms - x.ms);
  return { told: true, dark, deep, share: part(deep, dark), why, awake: Math.max(dark - deep - total(why, 'ms'), 0) };
}

// What else is recorded of an hour, each with its size. None of it is told as a cause.
function meanwhile(rows, events) {
  const ms = (name, v) => (v >= 1000 ? [`${name} for ${duration(v)}`] : []);
  const count = (n, one, many) => (n ? [`${n} ${n === 1 ? one : many}`] : []);
  return [
    ...ms('on external power', total(rows, 'supply_ms')),
    ...ms('connected', rows.reduce((n, h) => n + connectedMs(h), 0)),
    ...ms('advertising fast', total(rows, 'adv_fast_ms')),
    ...ms('the motion sensor streaming', total(rows, 'motion_ms')),
    ...count(total(rows, 'flash_written'), 'flash page written', 'flash pages written'),
    ...count(events.filter((e) => e.kind === 'start').length, 'restart', 'restarts'),
    ...count(events.filter((e) => e.kind === 'clock').length, 'change of the clock', 'changes of the clock'),
    ...(cameOn(rows) ? [`the screen came on ${times(cameOn(rows))}`] : []),
  ];
}

/*
 * An hour of the day. state is what its deep sleep is judged as: 'low', 'fine', 'short' of dark,
 * or null where there is no share.
 */
function hourOf(o, rows, events) {
  const deep = deepOf(o, rows);
  return { deep, ms: total(rows, 'span_ms'), on: cameOn(rows), pct: rows.filter(gauged).at(-1)?.pct1 ?? null, meanwhile: meanwhile(rows, events),
    state: deep.share === null ? null : deep.dark < LEAST_DARK_MS ? 'short' : deep.share < LOW_DEEP ? 'low' : 'fine' };
}

/*
 * Why the screen stayed lit, on the evidence of its event alone: the inputs, what ended it and the
 * time after the last input. What was in front is no evidence for it.
 */
export function whyLit(e) {
  if (!Number.isFinite(e.end) || !Number.isFinite(e.tail_ms)) return 'not known, as what ended it is not recorded by this version';
  const n = num(e.extra);
  const ended = { [END.TIMEOUT]: 'the timeout ended it', [END.WRIST]: 'the lowered wrist ended it' }[e.end];
  const busy = Math.max(e.ms - e.tail_ms, 0);
  if (!n || busy < e.tail_ms) {
    if (!ended) return 'not known, nor what ended it';
    return `${n ? `after ${inputs(n)} ` : ''}nothing was done for ${duration(e.tail_ms)}; ${ended}`;
  }
  // Ended by the timeout, the time after the last input is the timeout as it was set
  const keeps = Math.max(INPUT_KEEPS_MS, e.end === END.TIMEOUT ? e.tail_ms : 0);
  if (busy > n * keeps) return `not known, as ${inputs(n)} ${n === 1 ? 'does' : 'do'} not account for so long`;
  return `kept lit by ${inputs(n)}; ${ended ? `${ended} ${duration(e.tail_ms)} after the last` : 'what ended it is not known'}`;
}

// The day's longest stretches with the screen lit, with what was in front meanwhile
function longestLit(o, events) {
  const fronts = o.d.events.filter((e) => e.kind === 'front');
  return events.filter((e) => e.kind === 'lit').sort((a, b) => b.ms - a.ms || a.utc - b.utc).slice(0, LONGEST).map((e) => {
    const names = new Map();
    for (const f of fronts) {
      // Both are told to begin at a whole second, so that a neighbour can overlap by one
      const ms = Math.min(f.utc * 1000 + f.ms, e.utc * 1000 + e.ms) - Math.max(f.utc, e.utc) * 1000;
      if (ms > Math.min(1000, f.ms / 2)) names.set(f.detail, (names.get(f.detail) ?? 0) + f.ms);
    }
    return { event: e, why: whyLit(e), front: [...names].sort((a, b) => b[1] - a[1]).map(([id, ms]) => ({ name: nameOf(o.d, 'app', id), ms })) };
  });
}

// ---- the report

/*
 * The report of a diary: { days, versions, orphans }. A day has its numbers, as the functions above
 * give them; outline() puts them in words. versions is compare()'s of this diary, orphans the
 * number of rows of hours that did not come.
 */
export function report(d) {
  const o = open(d);
  const seqs = new Set(d.hours.map((h) => h.seq));
  const days = groupDays(d).map((g) => {
    const rows = g.hours.flatMap((h) => h.parts).sort((a, b) => a.seq - b.seq);
    const gauge = rows.filter(gauged);
    const alone = stretches(rows);
    const lit = total(rows, 'lit_ms');
    const threads = threadsOf(o, rows);
    return {
      day: g.day, offset: g.offset, events: g.events, rows, ms: total(rows, 'span_ms'), underWay: rows.some((h) => h.flags & FLAG.UNDER_WAY),
      battery: { from: gauge[0]?.pct0 ?? null, to: gauge.at(-1)?.pct1 ?? null, supply_ms: total(rows, 'supply_ms'),
        fall: alone.length ? alone.reduce((n, s) => n + s.fall, 0) : null },
      run_ms: allRun(rows), lit_ms: lit, light: lit ? (total(rows, 'light') * 1000) / lit : null, on: cameOn(rows),
      by: Object.fromEntries(WAKES.map((k) => [k, total(rows, `wake_${k}`)])),
      apps: appsOf(o, rows, threads), threads, longest: longestLit(o, g.events), wakes: wakesOf(o, rows),
      raises: { n: total(rows, 'raises'), on: total(rows, 'wake_wrist'), unused: total(rows, 'unused'), ms: o.has('hours', 'unused_ms') ? total(rows, 'unused_ms') : null },
      deep: deepOf(o, rows),
      clock: Array.from({ length: 24 }, (_, i) => {
        const parts = g.hours.filter((h) => h.hour === i).flatMap((h) => h.parts);
        return parts.length ? hourOf(o, parts, g.events.filter((e) => e.time && localHour(e.utc, e.offset) === i)) : null;
      }),
    };
  });
  return { days, versions: compare([d]), orphans: [...d.apps, ...d.threads, ...(d.wakes ?? [])].filter((r) => !seqs.has(r.hour)).length };
}

// ---- numbers as text

export function share(x) {
  if (x === null) return '–';
  if (x > 0 && x < 0.001) return '<0.1%';
  if (x < 1 && x >= 0.9995) return '>99.9%';
  // Of what is nearly nothing or nearly all the tenths matter
  return `${(x * 100).toFixed((x > 0 && x < 0.0995) || (x > 0.8 && x < 1) ? 1 : 0).replace(/\.0$/, '')}%`;
}

const few = (v) => (v > 0 && v < 0.05 ? '<0.1' : v.toFixed(v > 0 && v < 9.95 ? 1 : 0));
const seconds = (v) => `${few(v)} s`;
const times = (n) => `${n} ${n === 1 ? 'time' : 'times'}`;
const list = (names) => (names.length < 2 ? names.join('') : `${names.slice(0, -1).join(', ')} and ${names.at(-1)}`);
const upper = (s) => s[0].toUpperCase() + s.slice(1);
const hh = (h) => `${String(h % 24).padStart(2, '0')}:00`;

const DAYS = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'];
const MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'];

// "Monday 21 December 2026"; the year left out where it is plain
export function dayName(day, year = true) {
  if (day === null) return 'Before the clock was set';
  const t = new Date(`${day}T00:00:00Z`);
  return `${DAYS[t.getUTCDay()]} ${t.getUTCDate()} ${MONTHS[t.getUTCMonth()]}${year ? ` ${t.getUTCFullYear()}` : ''}`;
}

/*
 * ---- in words: blocks, which the page and usage.mjs each show in their way
 *
 *   { text }                      a sentence
 *   { note }                      a remark
 *   { warn }                      one that is not to be overlooked
 *   { item: { title, lines } }    one of several alike
 *   { table: { title, head, rows, text, parts } }   rows of strings. text: the columns that are no
 *                                 numbers, the last of which takes the room; parts: a share for
 *                                 each row, for a bar, or null
 *   { chart: the day's clock, table }               the hours as columns, and as a table
 */
const say = (text) => ({ text });
const note = (text) => ({ note: text });
const table = (title, head, rows, o = {}) => ({ table: { title, head, rows, text: o.text ?? [0], parts: o.parts ?? null } });
const unrecorded = (what) => note(`Not recorded by this version: ${list(what)}.`);
const leftOut = (n, day, what) => (n ? [note(`The ${what} of ${n} of the day's ${day.rows.length} records did not come or are gone from the watch. Those records are left out here.`)] : []);

function cpuBlocks(day) {
  const { list: apps, rest, all, left, frames } = day.apps;
  if (!apps.length) return [say(`The CPU was awake for ${duration(day.run_ms)}. No app is recorded in front.`), ...leftOut(left, day, 'apps')];
  const lack = [...(frames ? [] : ['the frames of an app']), ...(day.threads.told ? [] : ['the cycles of a thread in the dark'])];
  return [
    table('', ['In front', 'CPU awake', 'Share', 'Per minute'], [
      ...apps.map((a) => [a.name, duration(a.run_ms), share(a.share), a.lit_ms ? seconds((a.run_ms * 60000) / a.lit_ms / 1000) : '–']),
      ['In the dark, or before anything was in front', duration(rest), share(part(rest, all) ?? 0), '']], { parts: [...apps.map((a) => a.share), part(rest, all) ?? 0] }),
    note('CPU awake with an app in front has the system\'s work for the app in it. Per minute is of its time in front.'),
    ...leftOut(left, day, 'apps'),
    table('What the apps did', ['', 'Frames/s', 'Graphics', 'Own thread', 'In the dark'], apps.map((a) => [a.name,
      frames && a.lit_ms ? few((a.frames * 1000) / a.lit_ms) : '–', a.lit_ms ? duration(a.gpu_us / 1000) : '–',
      a.own ? share(a.own.share) : '–', a.own ? share(a.own.dark) : '–'])),
    note('Frames and graphics are while it was in front. Own thread is only the app\'s code, as a share of the cycles of all threads, and the last column the part of it that ran in the dark.'),
    ...(lack.length ? [unrecorded(lack)] : []), ...leftOut(day.threads.left, day, 'threads'),
  ];
}

const BY = { crown: 1, lower: 2, touch: 3, wrist: 4, other: 0 };

function screenBlocks(day) {
  const { inputs: hasInputs, tail, left } = day.apps;
  const apps = day.apps.list.filter((a) => a.visits || a.lit_ms).sort((a, b) => b.lit_ms - a.lit_ms || (a.name < b.name ? -1 : 1));
  const lit = total(apps, 'lit_ms');
  const by = Object.entries(day.by).filter(([, n]) => n).sort((a, b) => b[1] - a[1]).map(([k, n]) => `${n} by ${litBy(BY[k])}`);
  const out = [say(`The screen came on ${times(day.on)}${by.length ? `, ${list(by)}` : ''}. It was lit for ${duration(day.lit_ms)}${day.light === null ? '' : `, at ${Math.round(day.light)}% of its brightness on average`}.`)];
  if (apps.length) {
    const lack = [...(hasInputs ? [] : ['the inputs of an app']), ...(tail ? [] : ['the time lit after the last input'])];
    out.push(table('', ['In front', 'Visits', 'Time', 'Inputs', 'After last'], apps.map((a) => [a.name, String(a.visits), duration(a.lit_ms),
      hasInputs ? String(a.inputs) : '–', tail ? duration(a.tail_ms) : '–']), { parts: apps.map((a) => part(a.lit_ms, lit) ?? 0) }),
    note('In front is what was shown, not what kept the screen lit. The last column is how long it stayed lit after the last input.'),
    ...(lack.length ? [unrecorded(lack)] : []));
  }
  out.push(...leftOut(left, day, 'apps'));
  if (day.longest.length) {
    out.push(table('Longest lit', ['At', 'For', ''], day.longest.map(({ event: e, front, why }) => {
      const names = front.slice(0, 3).map((f) => `${f.name} ${duration(f.ms)}`);
      if (front.length > 3) names.push(`${front.length - 3} more`);
      return [e.time ?? '–', duration(e.ms), `Turned on by ${litBy(e.detail)}, ${inputs(num(e.extra))}. In front: ${names.length ? list(names) : 'not recorded'}. Why it stayed lit: ${why}.`];
    }), { text: [0, 2] }));
  }
  return out;
}

function wakeBlocks(day) {
  const w = day.wakes;
  const out = [];
  if (!w) out.push(unrecorded(['what woke the CPU']));
  else if (!w.all) out.push(say(`No wake is recorded in ${duration(w.dark)} of dark.`));
  else {
    out.push(say(`The CPU woke ${times(w.all)} in ${duration(w.dark)} of dark, ${few(w.hourly)} an hour.`));
    const unknown = `The cause of ${share(w.unknown)} of the wakes is not known.`;
    if (w.unknown > MUCH_UNKNOWN) out.push({ warn: `${unknown} With it known, the order below could be another one.` });
    else if (w.unknown) out.push(note(unknown));
    out.push(table('', ['Woken by', 'Deep', 'Light', 'Share', 'An hour'], w.list.map((x) => [x.name, String(x.deep), String(x.idle), share(x.share), few(x.hourly)]),
      { parts: w.list.map((x) => x.share) }),
    note('Deep and light are the wakes from deep sleep and from a light wait. An hour is one of dark.'));
  }
  if (w) out.push(...leftOut(w.left, day, 'wakes'));
  const { list: threads, told, left } = day.threads;
  if (!told) return [...out, unrecorded(['the cycles of a thread in the dark'])];
  const dark = threads.filter((t) => t.dark).sort((a, b) => b.dark - a.dark);
  const all = total(dark, 'dark'), more = dark.slice(TOP_THREADS);
  const rows = [...dark.slice(0, TOP_THREADS), ...(more.length ? [{ name: `${more.length} more`, dark: total(more, 'dark') }] : [])];
  if (rows.length) {
    out.push(table('What ran in the dark', ['Thread', 'Million cycles', 'Share'], rows.map((t) => [t.name, few(t.dark / 1000), share(part(t.dark, all))]), { parts: rows.map((t) => part(t.dark, all)) }),
      note('This is the work that was done, not what woke the CPU. idle has the way to sleep and back, and the interrupts.'));
  }
  return [...out, ...leftOut(left, day, 'threads')];
}

function raiseBlocks(day) {
  const { n, on, unused, ms } = day.raises;
  if (!n && !on) return [say('No raise of the wrist is recorded.')];
  return [
    table('', ['', 'Number', 'Share'], [['Raises of the wrist', String(n), ''], ['Of these turned the screen on', String(on), n >= on ? share(part(on, n)) : ''],
      ['Of these without any input', String(unused), share(part(unused, on))]]),
    ms === null ? unrecorded(['how long the screen was lit without an input']) :
      say(`Raises without an input lit the screen for ${duration(ms)} in all${day.lit_ms ? `, ${share(part(ms, day.lit_ms))} of the time it was lit` : ''}.`),
    note('To the watch a glance at the time looks the same, so this is the most that can have been in vain.'),
  ];
}

const deepText = (x) => `${share(x.share)} of ${duration(x.dark)} dark`;

// An hour of the chart, read
export function hourText(c, h) {
  const when = `${hh(h)} to ${hh(h + 1)}: `;
  if (!c) return `${when}no record`;
  const what = c.state !== null ? `in deep sleep for ${deepText(c.deep)}${{ low: ', which is low', short: ', too little to judge', fine: '' }[c.state]}` :
    c.deep.told ? 'never dark' : 'deep sleep is not recorded';
  return `${when}${what}. The screen came on ${times(c.on)}${c.pct === null ? '' : `, battery ${c.pct}%`}.`;
}

// The hour with the lowest share of those that are judged, or null
export const lowestHour = (clock) => clock.reduce((best, c, h) => (['low', 'fine'].includes(c?.state) && (best === null || c.deep.share < clock[best].deep.share) ? h : best), null);

function deepBlocks(day) {
  const { deep, clock } = day;
  const out = [];
  if (!deep.told) return [unrecorded(['deep sleep in the dark', 'why the CPU waited lightly'])];
  if (deep.share === null) out.push(say('The watch was never dark.'));
  else {
    out.push(say(`In deep sleep for ${deepText(deep)}. The time lit is not in it.`));
    const why = [...(deep.awake ? [['CPU awake', deep.awake]] : []), ...deep.why.map((w) => [`Light wait: ${w.name}`, w.ms])];
    if (why.length) out.push(table('The rest of the dark', ['', 'Time', 'Of the dark'], why.map(([name, ms]) => [name, duration(ms), share(part(ms, deep.dark))])));
  }
  if (clock.some(Boolean)) {
    out.push({ chart: clock, ...table('Hour by hour', ['Hour', 'Dark', 'Deep sleep', 'Came on', 'Battery'], clock.flatMap((c, h) => (c ? [[`${hh(h)}${c.state === 'low' ? ' low' : ''}`,
      duration(c.deep.dark), share(c.deep.share), String(c.on), c.pct === null ? '–' : `${c.pct}%`]] : []))) });
  }
  const judged = clock.filter((c) => c?.state === 'low' || c?.state === 'fine').length;
  const low = clock.map((c, h) => ({ c, h })).filter(({ c }) => c?.state === 'low');
  if (!judged) return [...out, say(`No hour had the ${duration(LEAST_DARK_MS)} of dark it takes to judge it.`)];
  if (!low.length) return [...out, say(`No hour was low, which is under ${share(LOW_DEEP)} of at least ${duration(LEAST_DARK_MS)} of dark.`)];
  const lost = ({ c }) => c.deep.dark - c.deep.deep;
  const shown = [...low].sort((a, b) => lost(b) - lost(a)).slice(0, MOST_LOW).sort((a, b) => a.h - b.h);
  out.push(say(`${low.length} of ${judged} ${judged === 1 ? 'hour' : 'hours'} with at least ${duration(LEAST_DARK_MS)} of dark ${low.length === 1 ? 'was' : 'were'} low, under ${share(LOW_DEEP)}.${low.length > shown.length ? ` The ${shown.length} that lost the most:` : ''}`));
  for (const { c, h } of shown) {
    const why = c.deep.why.filter((w) => w.ms >= 1000).map((w) => `${duration(w.ms)}, ${w.name}`);
    const told = why.length ? ` Light waits: ${why.join('; ')}.` : '';
    out.push({ item: { title: `${hh(h)} to ${hh(h + 1)}, ${deepText(c.deep)}`, lines: [
      `Out of deep sleep for ${duration(lost({ c }))}.${told}${c.deep.awake ? ` The CPU was awake for ${duration(c.deep.awake)}.` : ''}`,
      `Meanwhile: ${c.meanwhile.length ? c.meanwhile.join(', ') : 'nothing else recorded'}.`] } });
  }
  return [...out, note('Meanwhile is what else is recorded of the hour. It need not be the cause.')];
}

const sumOf = (key) => (rows) => total(rows, key);
// What is at work for a time, by the word for it in the summary's sources; the CPU needs none
const AT_WORK = [
  ['panel', 'Screen lit', sumOf('lit_ms')],
  ['touch', 'Touch controller scanning', sumOf('touch_ms')],
  ['gpu', 'Graphics unit', (rows) => total(rows, 'gpu_us') / 1000],
  [null, 'CPU awake', allRun],
  ['motion', 'Motion sensor streaming', sumOf('motion_ms')],
  ['motor', 'Vibration motor', sumOf('motor_ms')],
  ['advertising', 'Bluetooth advertising, slow', sumOf('adv_slow_ms')],
  ['advertising', 'Bluetooth advertising, fast', sumOf('adv_fast_ms')],
  ['connection', 'Bluetooth connected, idle', sumOf('conn_idle_ms')],
  ['connection', 'Bluetooth connected, fast', sumOf('conn_fast_ms')],
];
const COUNTED = [
  ['frames', 'Frames written to the screen'], ['sent', 'Bluetooth packets sent'], ['received', 'Bluetooth packets received'],
  ['flash_read', 'Flash pages read'], ['flash_written', 'Flash pages written'], ['flash_erased', 'Flash blocks erased'],
];

function workBlocks(d, day) {
  // The watch names the sources it has heard from. One it has not, with nothing counted, is no 0.
  const told = d.summary.sources ?? [];
  const silent = (word, v) => word && told.length && !v && !told.includes(word);
  const rows = [], counts = [], quiet = [];
  for (const [word, name, of] of AT_WORK) {
    const ms = of(day.rows);
    if (silent(word, ms)) quiet.push(name);
    else rows.push([word === 'panel' && day.light !== null ? `${name}, at ${Math.round(day.light)}% of its brightness` : name, ms]);
    if (word !== null) continue;
    for (const k of Object.keys(day.rows[0] ?? {}).filter(isRun)) {
      const hz = Number(d.names.rate[k.slice(3, -3)]), at = total(day.rows, k);
      if (at) rows.push([`CPU awake at ${hz > 0 ? `${hz / 1e6} MHz` : `rate ${k.slice(3, -3)}`}`, at]);
    }
  }
  for (const [key, name] of COUNTED) {
    const n = total(day.rows, key);
    if (silent(key, n)) quiet.push(name);
    else counts.push([name, String(n), few(day.ms ? (n * 3600000) / day.ms : 0)]);
  }
  return [
    say('These are times, not shares of the battery. The watch cannot measure its current, and how an hour of one compares with an hour of another is not known.'),
    table('', ['', 'Time', 'Part of the time'], rows.map(([name, ms]) => [name, duration(ms), share(part(ms, day.ms) ?? 0)]), { parts: rows.map(([, ms]) => part(ms, day.ms) ?? 0) }),
    ...(counts.length ? [table('How often', ['', 'Number', 'An hour'], counts)] : []),
    ...(quiet.length ? [note(`Nothing has been told of these since the watch started: ${list(quiet)}. Either they were not at work, or this build does not count them.`)] : []),
  ];
}

/*
 * What is worth a look on a day, by the limits above and nothing else: at most FINDINGS sentences,
 * each with its number; none if nothing stands out
 */
export function findings(day) {
  const out = [];
  const low = day.clock.filter((c) => c?.state === 'low').length;
  if (low) {
    const h = lowestHour(day.clock);
    out.push(`Deep sleep was low in ${low} ${low === 1 ? 'hour' : 'hours'}, ${low === 1 ? '' : 'the lowest '}from ${hh(h)} to ${hh(h + 1)}: ${deepText(day.clock[h].deep)}.`);
  }
  const idle = day.events.filter((e) => e.kind === 'lit' && num(e.tail_ms) >= LONG_IDLE_MS).sort((a, b) => b.tail_ms - a.tail_ms);
  if (idle.length) out.push(`The screen stayed lit for ${duration(idle[0].tail_ms)} after the last input, turned on at ${idle[0].time ?? 'an unknown time'}${idle.length > 1 ? `, and ${times(idle.length - 1)} more for at least ${duration(LONG_IDLE_MS)}` : ''}.`);
  const { unused, on, ms } = day.raises;
  if (unused >= MANY_UNUSED) out.push(`The wrist lit the screen ${times(unused)} without an input, of ${on}${ms === null ? '' : `, ${duration(ms)} in all`}.`);
  const w = day.wakes;
  if (w && w.all >= LEAST_WAKES) {
    const often = w.list.filter((x) => x.hourly >= OFTEN_WAKES);
    if (often.length) out.push(`${often[0].name}: ${few(often[0].hourly)} wakes in an hour of dark${often.length > 1 ? `, and ${often.length - 1} more ${often.length === 2 ? 'source' : 'sources'} with at least ${OFTEN_WAKES}` : ''}.`);
    if (w.unknown > MUCH_UNKNOWN) out.push(`The cause of ${share(w.unknown)} of ${w.all} wakes in the dark is not known.`);
  }
  const lit = total(day.apps.list, 'lit_ms'), tail = total(day.apps.list, 'tail_ms');
  if (day.apps.tail && lit >= LEAST_FRONT_MS && tail > MOST_IDLE_LIT * lit) out.push(`After the last input the screen stayed lit for ${duration(tail)} in all, ${share(tail / lit)} of the time it was lit.`);
  const busy = day.apps.list.find((a) => a.lit_ms >= LEAST_FRONT_MS && a.run_ms >= BUSY_FRONT * a.lit_ms);
  if (busy) out.push(`The CPU was awake for ${share(busy.run_ms / busy.lit_ms)} of the ${duration(busy.lit_ms)} with ${busy.name} in front.`);
  return out.slice(0, FINDINGS);
}

/*
 * A day in words: { title, note, tiles: [{ label, value, note }], findings, parts, detail }. parts
 * are [{ key, title, blocks }] in the order of the questions the report is there for; detail is one
 * more, tables to be folded. A day of which only events came has no tiles and no parts.
 */
export function outline(d, day) {
  const b = day.battery;
  const zone = day.offset ? `UTC${day.offset < 0 ? '-' : '+'}${Math.floor(Math.abs(day.offset) / 60)}${day.offset % 60 ? `:${String(Math.abs(day.offset) % 60).padStart(2, '0')}` : ''}` : 'UTC';
  const threads = day.threads.list;
  const none = !day.rows.length;
  return {
    title: dayName(day.day), note: none ? 'Only events are recorded' : `${duration(day.ms)} recorded${day.underWay ? ', still under way' : ''}, ${zone}`,
    tiles: none ? [] : [
      { label: 'Battery', value: b.from === null ? '–' : `${b.from}% → ${b.to}%`,
        note: `${duration(Math.max(day.ms - b.supply_ms, 0))} on the battery alone${b.fall === null ? '' : `, a fall of ${b.fall}%`}` },
      { label: 'Screen lit', value: duration(day.lit_ms), note: `${share(part(day.lit_ms, day.ms))} of the time` },
      { label: 'Deep sleep', value: share(day.deep.share), note: day.deep.share === null ? 'not known' : `of ${duration(day.deep.dark)} dark` },
      { label: 'CPU awake', value: duration(day.run_ms), note: `${share(part(day.run_ms, day.ms))} of the time` },
    ],
    findings: findings(day),
    parts: none ? [] : [
      { key: 'cpu', title: 'CPU by app', blocks: cpuBlocks(day) },
      { key: 'screen', title: 'Screen by app', blocks: screenBlocks(day) },
      { key: 'wakes', title: 'What woke the CPU in the dark', blocks: wakeBlocks(day) },
      { key: 'raises', title: 'Raises of the wrist', blocks: raiseBlocks(day) },
      { key: 'deep', title: 'Deep sleep in the dark', blocks: deepBlocks(day) },
      { key: 'work', title: 'How long each was at work', blocks: workBlocks(d, day) },
    ],
    detail: { key: 'detail', title: 'In detail', blocks: [
      ...(day.events.length ? [table(`Timeline, ${day.events.length} ${day.events.length === 1 ? 'event' : 'events'}`, ['At', 'For', ''],
        day.events.map((e) => [e.time ?? '–', e.ms ? duration(e.ms) : '', eventText(d, e)]), { text: [0, 2] })] : []),
      ...(threads.length ? [table('All threads, by CPU cycles', ['', 'Million cycles', 'Share'], threads.map((t) => [t.name, few(t.kcycles / 1000), share(t.share)]), { parts: threads.map((t) => t.share) })] : []),
    ] },
  };
}

// ---- two versions

// The value at q of a list of [value, weight]: each stands in the middle of its weight, and between
// two of them is a line
export function quantile(values, q) {
  const sorted = values.filter(([, w]) => w > 0).sort((a, b) => a[0] - b[0]);
  const weight = sorted.reduce((n, [, w]) => n + w, 0);
  let before = 0, last = null;
  for (const [v, w] of sorted) {
    const at = (before + w / 2) / weight;
    if (at >= q) return last ? last.v + ((v - last.v) * (q - last.at)) / (at - last.at) : v;
    last = { v, at };
    before += w;
  }
  return last ? last.v : null;
}

/*
 * A figure of two versions: { name, before, now, verdict, text }. A side is { value, low, high,
 * lack }: low and high are the middle half of its values, lack is what it is short of. worse is 1 if
 * more is worse, -1 if less is, 0 if neither. A difference is told only if both sides have enough,
 * their middle halves do not meet and it is at least least.
 */
function figure(name, show, worse, before, now, names, least = LEAST_CHANGE * before.value) {
  const sides = [[before, names.before], [now, names.now]];
  const f = { name, before: before.value === null ? '–' : show(before.value), now: now.value === null ? '–' : show(now.value) };
  const unknown = sides.filter(([s]) => s.unrecorded).map(([, n]) => n);
  if (unknown.length) return { ...f, verdict: 'unrecorded', text: `not recorded by ${list(unknown)}` };
  const lack = sides.filter(([s]) => s.lack).map(([s, n]) => `${n} has ${s.lack}`);
  if (lack.length) return { ...f, verdict: 'unproven', text: `not enough evidence: ${list(lack)}` };
  const range = (s) => (show(s.low) === show(s.high) ? show(s.low) : `${show(s.low)} to ${show(s.high)}`);
  const halves = `middle half ${range(before)} before, ${range(now)} now`;
  if ((before.low <= now.high && now.low <= before.high) || Math.abs(now.value - before.value) < least) return { ...f, verdict: 'same', text: `no difference shown: ${halves}` };
  const more = now.value > before.value;
  const verdict = !worse ? (more ? 'more' : 'fewer') : more === worse > 0 ? 'worse' : 'better';
  return { ...f, verdict, text: `${verdict}: ${halves}` };
}

// A side from a value of each record: [value, weight], null for none, undefined if not recorded
function side(values) {
  if (values.includes(undefined)) return { value: null, unrecorded: true };
  const v = values.filter(Boolean);
  return { value: quantile(v, 0.5), low: quantile(v, 0.25), high: quantile(v, 0.75), lack: v.length < LEAST_RECORDS ? `${v.length} of the ${LEAST_RECORDS} records needed` : null };
}

/*
 * The battery's side, in percent an hour. Its values are of stretches, as an hour's fall is 0 or 1.
 * A stretch that fell by n whole percents fell by n - 1 to n + 1, so its range is that wide, and a
 * long one weighs more.
 */
function batterySide(rows) {
  const s = stretches(rows).filter((x) => x.ms > 0);
  const ms = total(s, 'ms'), fall = s.reduce((n, x) => n + x.fall, 0);
  const rates = (off) => s.map((x) => [((x.fall + off) * 3600000) / x.ms, x.ms]);
  const lack = [...(ms < LEAST_BATTERY_MS ? [`${duration(ms)} of the ${duration(LEAST_BATTERY_MS)} needed`] : []),
    ...(fall < LEAST_FALL ? [`a fall of ${Math.max(fall, 0)}% of the ${LEAST_FALL}% needed`] : [])];
  return { value: ms ? (fall * 3600000) / ms : null, low: quantile(rates(-1), 0.25), high: quantile(rates(1), 0.75), lack: lack.length ? list(lack) : null };
}

const STANDBY = [
  ['Deep sleep of the dark', share, -1, ({ o, h }) => (o.has('hours', 'dark_deep_ms') ? [part(num(h.dark_deep_ms), darkMs(h)), h.span_ms] : undefined), LEAST_DEEP_CHANGE],
  ['Wakes, an hour', few, 1, ({ o, h }) => {
    if (!o.d.wakes) return undefined;
    const w = o.of('wakes', [h]);
    return w.left ? null : [((total(w.rows, 'deep') + total(w.rows, 'idle')) * 3600000) / darkMs(h), h.span_ms];
  }],
  ['CPU awake, an hour', seconds, 1, ({ h }) => [(runMs(h) * 3600) / h.span_ms, h.span_ms]],
];
const IN_USE = [
  ['CPU awake, a minute', seconds, 1, ({ a }) => [(num(a.run_ms) * 60) / a.lit_ms, a.lit_ms]],
  // More of them is more work, and also what makes a page smooth
  ['Frames, a second', few, 0, ({ o, a }) => (o.has('apps', 'frames') ? [(num(a.frames) * 1000) / a.lit_ms, a.lit_ms] : undefined)],
  ['Lit after the last input', share, 1, ({ o, a }) => (o.has('apps', 'tail_ms') ? [part(num(a.tail_ms), a.lit_ms), a.lit_ms] : undefined)],
];

const ended = (h) => !(h.flags & FLAG.UNDER_WAY);
// A record that says something of standby
const standby = (h) => onBattery(h) && ended(h) && h.span_ms >= LEAST_RECORD_MS && num(h.lit_ms) < STANDBY_LIT * h.span_ms;

/*
 * The versions in some diaries, in the order they last ran: [{ name, rows, ms, from, to }]. An
 * hour that is in two diaries counts once. A diary that does not record its version is one of its
 * own among several, and none alone.
 */
function versionsOf(diaries) {
  const found = new Map();
  for (const d of diaries) {
    const o = open(d);
    const told = o.has('hours', 'build');
    if (!told && diaries.length < 2) continue;
    for (const h of d.hours.filter(placed)) {
      const name = told ? nameOf(d, 'build', h.build) : `an unnamed version (read ${String(d.read).slice(0, 16).replace('T', ' ')})`;
      if (name === OTHER) continue;
      if (!found.has(name)) found.set(name, new Map());
      const rows = found.get(name);
      // Read once while it was under way, and again when it had ended
      if (!(rows.get(h.utc)?.h.span_ms >= h.span_ms)) rows.set(h.utc, { o, h });
    }
  }
  return [...found].map(([name, by]) => {
    const rows = [...by.values()].sort((a, b) => a.h.utc - b.h.utc);
    const day = ({ h }) => localDay(h.utc, h.offset_min ?? 0);
    return { name, rows, ms: rows.reduce((n, { h }) => n + num(h.span_ms), 0), from: day(rows[0]), to: day(rows.at(-1)) };
  }).sort((a, b) => a.rows.at(-1).h.utc - b.rows.at(-1).h.utc);
}

/*
 * The last version in one or more diaries held against the one before it, or opts.now against
 * opts.before, by name: { versions, now, before, groups, why }. A group is one kind of situation,
 * the same for both: { title, figures, refused, note }, refused why it cannot be compared at all.
 * why says what is missing if there are no two versions. Throws for a name that is not there.
 */
export function compare(diaries, opts = {}) {
  const versions = versionsOf(diaries);
  const named = (name) => {
    const v = versions.find((x) => x.name === name);
    if (!v) throw new Error(`no version ${name}, only ${list(versions.map((x) => x.name)) || 'none'}`);
    return v;
  };
  const now = opts.now ? named(opts.now) : versions.at(-1) ?? null;
  const before = opts.before ? named(opts.before) : versions[versions.indexOf(now) - 1] ?? null;
  const out = { versions, now, before, groups: [], why: null };
  if (!now) out.why = diaries.some((d) => d.hours.length && !open(d).has('hours', 'build')) ? 'Which version ran is not recorded by this version.' : 'No version is recorded.';
  else if (!before || before === now) out.why = `There is no version before ${now.name} to compare it with.`;
  if (out.why) return out;

  const names = { before: before.name, now: now.name };
  const both = (f) => [f(before.rows), f(now.rows)];
  const figures = (defs, [a, b]) => defs.map(([name, show, worse, of, least]) => figure(name, show, worse, side(a.map(of)), side(b.map(of)), names, least));
  const battery = ([a, b]) => figure('Battery, an hour', (v) => `${v.toFixed(2)}%`, 1, batterySide(a.map((r) => r.h)), batterySide(b.map((r) => r.h)), names);
  const none = ([a, b]) => {
    const empty = [...(a.length ? [] : [names.before]), ...(b.length ? [] : [names.now])];
    return empty.length ? `not enough evidence: no such record of ${list(empty)}` : null;
  };

  for (const [title, fits] of [['Standby, not connected', (h) => connectedMs(h) < APART_CONNECTED * h.span_ms], ['Standby, connected', (h) => connectedMs(h) > (1 - APART_CONNECTED) * h.span_ms]]) {
    const sides = both((rows) => rows.filter(({ h }) => standby(h) && fits(h)));
    const refused = none(sides);
    out.groups.push({ title, refused, figures: refused ? [] : [...figures(STANDBY, sides), battery(sides)] });
  }

  const front = both((rows) => Map.groupBy(rows.flatMap(({ o, h }) => o.of('apps', [h]).rows.filter((a) => num(a.lit_ms)).map((a) => ({ o, a, name: nameOf(o.d, 'app', a.app) }))), (x) => x.name));
  const time = (rows) => (rows ?? []).reduce((n, { a }) => n + a.lit_ms, 0);
  const apps = [...new Set(front.flatMap((m) => [...m.keys()]))].filter((n) => n !== OTHER).sort((a, b) => time(front[1].get(b)) - time(front[1].get(a)) || (a < b ? -1 : 1));
  const enough = (name) => front.every((m) => time(m.get(name)) >= LEAST_FRONT_MS);
  for (const name of apps.filter(enough)) out.groups.push({ title: `In use: ${name}`, refused: null, figures: figures(IN_USE, front.map((m) => m.get(name))) });
  const short = apps.filter((n) => !enough(n));
  if (short.length) out.groups.push({ title: 'In use: other apps', figures: [], refused: `not enough evidence: not in front for ${duration(LEAST_FRONT_MS)} with both versions: ${list(short)}` });

  const days = both((rows) => rows.filter(({ h }) => onBattery(h) && ended(h)));
  const g = { title: 'All day on the battery', figures: [], refused: none(days) };
  if (!g.refused) {
    const [a, b] = days.map((rows) => {
      const hours = rows.map((r) => r.h);
      const ms = total(hours, 'span_ms'), lit = total(hours, 'lit_ms');
      return { lit: lit / ms, light: lit ? (total(hours, 'light') * 1000) / lit : null, connected: hours.reduce((n, h) => n + connectedMs(h), 0) / ms };
    });
    const apart = [...(Math.abs(a.lit - b.lit) > LIT_APART * Math.max(a.lit, b.lit) ? [`the screen was lit for ${share(a.lit)} of the time before and ${share(b.lit)} now`] : []),
      ...(a.light !== null && b.light !== null && Math.abs(a.light - b.light) > LIGHT_APART ? [`its mean brightness was ${Math.round(a.light)}% before and ${Math.round(b.light)}% now`] : [])];
    if (apart.length) g.refused = `not comparable: ${list(apart)}`;
    else Object.assign(g, { figures: [battery(days)], note: `Lit for ${share(a.lit)} of the time before and ${share(b.lit)} now, connected for ${share(a.connected)} and ${share(b.connected)}.` });
  }
  out.groups.push(g);
  return out;
}

// The comparison in words, as one of outline()'s parts
export function versionPart(v) {
  const span = (x) => `${x.name}, ${duration(x.ms)} recorded from ${x.from} to ${x.to}`;
  const part_ = { key: 'versions', title: 'Versions', blocks: [] };
  if (v.why) return { ...part_, blocks: [say(v.why)] };
  part_.blocks.push(say(`Now: ${span(v.now)}.`), say(`Before: ${span(v.before)}.`));
  for (const g of v.groups) {
    part_.blocks.push(g.refused ? { item: { title: g.title, lines: [`${upper(g.refused)}.`] } } :
      table(g.title, ['', 'Before', 'Now', ''], g.figures.map((f) => [f.name, f.before, f.now, upper(f.text)]), { text: [0, 3] }));
    if (g.note) part_.blocks.push(note(g.note));
  }
  part_.blocks.push(note(`Standby is records of at least ${duration(LEAST_RECORD_MS)} on the battery alone with the screen lit for under ${share(STANDBY_LIT)} of them. A difference is told only if both versions have ${LEAST_RECORDS} records, or for the battery ${duration(LEAST_BATTERY_MS)} and a fall of ${LEAST_FALL}%, the middle halves of their values do not meet, and the change is a tenth or more, or for deep sleep half a percent of the dark.`));
  return part_;
}
