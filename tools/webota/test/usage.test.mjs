// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The power diary against the stand-in watch: read whole, page by page, over the command line;
 * what a watch can do to it meanwhile; its parts of an hour and its days; what the report says of
 * them, by each of its limits, and what it must not say; two versions compared, or not; and all of
 * it as text and as the page's elements.
 */
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';

import { runCommand } from '../src/shell.js';
import * as limits from '../src/usage-report.js';
import { compare, dayName, findings, outline, quantile, report, share, stretches, versionPart, whyLit } from '../src/usage-report.js';
import { FLAG, TABLES, darkMs, duration, eventText, groupDays, loadUsage, mergeHours, parseSummary, parseTable, readUsage, shortfalls, toCsv, wakeSource } from '../src/usage.js';
import { showUsageReport } from '../src/usage-view.js';
import { atBoth } from './both.mjs';
import { ModelLink, OLD_USAGE, UsageModel, usageDays, usageHour } from './model.mjs';

const near = (a, b, what) => assert.ok(Math.abs(a - b) <= 1e-9 * Math.max(1, Math.abs(a), Math.abs(b)), `${what ?? ''} ${a} is not ${b}`);
const sum = (list, f) => list.reduce((n, x) => n + f(x), 0);
const T0 = 1797634800;

// A line run on a UsageModel, without the link
const on = (u) => async (line) => u.run(line);

// A diary of the given hours' rows, read already
const NAMES = { app: { 0: 'face', 1: 'launcher', 2: 'weather', 99: 'other' }, thread: { 10: 'gui', 11: 'weather', 12: 'idle', 99: 'other' },
  rate: { 0: '240000000', 1: '144000000', 2: '48000000', 3: '24000000' }, wait: { 20: 'system', 99: 'other' },
  irq: { 21: 'bluetooth', 22: 'key-crown', 23: 'key-down', 24: 'touch@38', 25: 'accelerometer@19', 26: 'charger@7', 27: 'gpio@500a0000', 28: 'mailbox@50002000' },
  wake: { 30: 'timer', 31: 'several', 32: 'unknown' }, build: { 0: 'A', 1: 'B', 2: 'C' } };
const diary = (hours, o = {}) => ({ format: 'janus-usage', read: '2026-12-21T12:00:00.000Z', summary: { sources: [] }, names: NAMES,
  hours: hours.map((h, i) => usageHour({ seq: i, utc: T0 + i * 3600, offset_min: 60, mv0: 4000, mv1: 4000, ...h })),
  apps: [], threads: [], wakes: [], events: [], gaps: [], problems: [], stopped: null, ...o });

// A part of a day's report in words, as one string
const wordsOf = (part) => part.blocks.flatMap((b) => [b.text, b.note, b.warn, ...(b.item ? [b.item.title, ...b.item.lines] : []),
  ...(b.table ? [b.table.title, ...b.table.head, ...b.table.rows.flat()] : [])]).filter(Boolean).join(' ');
const words = (d, day, key) => { const o = outline(d, day); return wordsOf([...o.parts, o.detail].find((p) => p.key === key)); };
const only = (d) => { const r = report(d); assert.equal(r.days.length, 1); return r.days[0]; };
// The rows of a table of a part, the first by its title or the one without
const cells = (d, day, key, title = '') => outline(d, day).parts.find((p) => p.key === key).blocks.find((b) => b.table?.title === title)?.table.rows;

// ---- reading

atBoth('the whole diary over the link: every row, in pages, as the watch has it', async (link) => {
  const u = new UsageModel();
  const l = await link(new ModelLink(244, { device: 'janus', usage: u }));
  const seen = [];
  const d = await readUsage((line) => runCommand(l, line), { onProgress: (done, total, what) => seen.push([done, total, what]) });
  assert.equal(d.stopped, null);
  assert.deepEqual(d.gaps, []);
  assert.deepEqual(d.problems, []);
  for (const t of TABLES) assert.deepEqual(d[t], u.diary[t], t);
  // More than one answer each
  for (const t of TABLES) assert.ok(u.asked.filter((a) => a.startsWith(`usage ${t} `)).length > 1, t);
  assert.equal(d.summary.session, 5);
  assert.equal(d.names.app[3], 'Mail, "new" <b>&amp;</b>');
  assert.equal(d.names.app[4], '天气');
  assert.equal(d.names.thread[12], 'Mail, "new" <b>&amp;</b>');
  assert.deepEqual([20, 24, 26, 30].map((id) => wakeSource(d, id)), [{ kind: 'wait', name: 'system' }, { kind: 'irq', name: 'accelerometer@19' }, { kind: 'wake', name: 'timer' }, null]);
  // Progress only goes on, and ends at its end
  assert.ok(seen.every(([done], i) => !i || done >= seen[i - 1][0]));
  assert.deepEqual(seen.at(-1).slice(0, 2), [seen[0][1], seen[0][1]]);
});

atBoth('no diary: a build without one, and one without a command line', async (link) => {
  const l = await link(new ModelLink(244)), none = await link(new ModelLink(244, { shell: 'none' }));
  await assert.rejects(readUsage((line) => runCommand(l, line)), /keeps no power diary/);
  await assert.rejects(readUsage(async () => ({ ret: -22, cut: false, output: '' })), /keeps no power diary/);
  await assert.rejects(readUsage((line) => runCommand(none, line)), /no command line/);
});

test('the summary: any mark between first and end, unknown words, nothing else', () => {
  for (const mark of ['-', '..', ',', ':']) {
    const s = parseSummary(`version=1 hours=3${mark}12 events=40${mark}90 new=x sources=panel+gpu_us`);
    assert.deepEqual([s.hours, s.events], [{ first: 3, end: 12 }, { first: 40, end: 90 }]);
    assert.deepEqual(s.sources, ['panel', 'gpu_us']);
  }
  assert.equal(parseSummary('ran: usage\n'), null);
});

test('columns by the names in the first line: another order, new ones', async () => {
  const u = new UsageModel();
  u.columns = { hours: ['pct1', 'brand_new', 'seq', 'utc', 'flags', 'span_ms', 'lit_ms'], events: ['kind', 'seq', 'extra', 'detail', 'ms', 'utc'] };
  const d = await readUsage(on(u));
  assert.deepEqual(d.problems, []);
  assert.equal(d.hours.length, u.diary.hours.length);
  assert.deepEqual(d.hours[20], { pct1: u.diary.hours[20].pct1, brand_new: 0, seq: 20, utc: u.diary.hours[20].utc, flags: 0,
    span_ms: 3600000, lit_ms: u.diary.hours[20].lit_ms });
  // And without the two of a later version
  const { end, tail_ms, ...event } = u.diary.events[5];
  assert.deepEqual([d.events[5], end, tail_ms], [event, 0, 0]);
});

test('a table: half a line, short lines, a comma in the last column, CR LF', () => {
  const t = parseTable('seq,utc,ms\n1,2,3\n4,5\n6,7,8\n9,10,1', 'seq', true);
  assert.deepEqual(t, { columns: ['seq', 'utc', 'ms'], rows: [{ seq: 1, utc: 2, ms: 3 }, { seq: 6, utc: 7, ms: 8 }], bad: 1 });
  // Not cut: the last line needs no end
  assert.equal(parseTable('seq,utc,ms\n9,10,1', 'seq').rows.length, 1);
  assert.deepEqual(parseTable('kind,id,name\r\napp,3,a,b, c\r\napp,4,12\r\n', 'id').rows,
    [{ kind: 'app', id: 3, name: 'a,b, c' }, { kind: 'app', id: 4, name: '12' }]);
  assert.equal(parseTable('error\n', 'seq'), null);
  assert.equal(parseTable('', 'seq'), null);
});

test('hours overwritten while they are read: said, and the rest read', async () => {
  const u = new UsageModel();
  let moved = false;
  const d = await readUsage(async (line) => {
    // The ring goes on under the reader's feet once
    if (line === 'usage hours 0' && !moved) {
      moved = true;
      u.first.hours = 5;
    }
    return u.run(line);
  });
  assert.equal(d.hours[0].seq, 5);
  assert.equal(d.hours.at(-1).seq, u.diary.hours.at(-1).seq);
  assert.deepEqual(d.gaps, [{ table: 'hours', from: 0, to: 4, why: 'overwritten' }]);
  assert.deepEqual(shortfalls(d), ['Missing: hours 0 to 4 (overwritten).']);
  // Its apps are asked for from the first hour that came
  assert.ok(u.asked.includes('usage apps 5') && !u.asked.includes('usage apps 0'));
});

test('apps gone before their hours: the first ones left are found', async () => {
  const u = new UsageModel(undefined, { firstRows: { apps: 23, threads: 0, wakes: 0 } });
  const d = await readUsage(on(u));
  assert.deepEqual(d.gaps, [{ table: 'apps', from: 0, to: 22, why: 'overwritten' }]);
  assert.deepEqual(d.apps, u.diary.apps.filter((a) => a.hour >= 23));
  assert.equal(d.threads.length, u.diary.threads.length);
  assert.ok(u.asked.filter((a) => a.startsWith('usage apps')).length < 16);
});

test('rows gone without a word: said all the same', async () => {
  const u = new UsageModel(undefined, { firstRows: { apps: 23, threads: 30, wakes: 12 }, silent: true });
  const d = await readUsage(on(u));
  // Only the hours in which the screen was lit owe an app
  const lit = u.diary.hours.filter((h) => h.lit_ms && h.seq < u.diary.apps.find((a) => a.hour >= 23).hour).map((h) => h.seq);
  assert.deepEqual(d.gaps, [{ table: 'apps', from: lit[0], to: lit.at(-1), why: 'the watch gave none' },
    { table: 'threads', from: 0, to: 29, why: 'the watch gave none' }, { table: 'wakes', from: 0, to: 11, why: 'the watch gave none' }]);
  assert.deepEqual(d.apps, u.diary.apps.filter((a) => a.hour >= 23));
});

test('a version that tells no wakes: not a failure, and none recorded', async () => {
  const u = new UsageModel(undefined, OLD_USAGE);
  const d = await readUsage(on(u));
  assert.equal(d.wakes, null);
  assert.deepEqual([d.gaps, d.problems, d.stopped], [[], [], null]);
  assert.deepEqual(u.asked.filter((a) => a.startsWith('usage wakes')), ['usage wakes 0']);
  assert.equal(d.events.length, u.diary.events.length);
  assert.ok(!('unused_ms' in d.hours[0]) && !('tail_ms' in d.apps[0]) && !('end' in d.events[0]));
  // Any other error is one
  const n = new UsageModel();
  const e = await readUsage(async (line) => (line.startsWith('usage wakes') ? { ret: -5, cut: false, output: '' } : n.run(line)));
  assert.deepEqual([e.wakes, e.gaps.map((g) => [g.table, g.why])], [[], [['wakes', '"usage wakes 0" returned -5']]]);
});

test('more names than an answer holds', async () => {
  const many = () => {
    const u = new UsageModel();
    u.diary.names.thread = Array.from({ length: 120 }, (_, i) => `a thread with a name ${i}`);
    return u;
  };
  let u = many();
  let d = await readUsage(on(u));
  assert.equal(Object.keys(d.names.thread).length, 120);
  assert.deepEqual(d.problems, []);
  // A watch that knows no further answer: the names of the first, and no end of asking
  u = Object.assign(many(), { moreNames: false });
  d = await readUsage(on(u));
  assert.ok(Object.keys(d.names.thread).length > 40 && Object.keys(d.names.thread).length < 120);
  assert.equal(u.asked.filter((a) => a.startsWith('usage names')).length, 2);
  // One that says so, and one that gives the same names whatever it is asked
  d = await readUsage(async (line) => (line === 'usage names' ? { ...u.run(line), cut: true } : u.run(line)));
  assert.match(d.problems[0], /did not all fit/);
  u = many();
  d = await readUsage(async (line) => u.run(line.replace(/^usage names .*/, 'usage names')));
  assert.equal(u.asked.filter((a) => a.startsWith('usage names')).length, 2);
});

test('a number missing in an answer, and one the watch refuses for good', async () => {
  const u = new UsageModel();
  const d = await readUsage(async (line) => {
    const r = u.run(line);
    if (line === 'usage events 0') return { ...r, output: r.output.replace(/^3,.*\n/m, '') };
    if (line.startsWith('usage threads')) return { ret: -5, cut: false, output: '' };
    return r;
  });
  const last = u.diary.hours.at(-1).seq;
  assert.deepEqual(d.gaps, [{ table: 'threads', from: 0, to: last, why: '"usage threads 0" returned -5' }, { table: 'events', from: 3, to: 3, why: 'not in the answer' }]);
  assert.equal(d.events.length, u.diary.events.length - 1);
  assert.deepEqual(d.threads, []);
  assert.equal(shortfalls(d)[0], `Missing: the threads of hours 0 to ${last} ("usage threads 0" returned -5).`);
  // The tables after it are read all the same
  assert.equal(d.hours.length, u.diary.hours.length);
});

test('answers cut off: the rest asked for again, an hour never taken in part', async () => {
  const u = new UsageModel();
  const d = await readUsage(async (line) => {
    const r = u.run(line);
    return line !== 'usage' && line !== 'usage names' && r.output.length > 700 ? { ...r, cut: true, output: r.output.slice(0, 700) } : r;
  });
  assert.deepEqual(d.gaps, []);
  for (const t of TABLES) assert.deepEqual(d[t], u.diary[t], t);
});

test('an hour too long for an answer is left out, and said', async () => {
  const u = new UsageModel();
  for (let app = 6; app < 90; app++) u.diary.apps.splice(u.diary.apps.findIndex((a) => a.hour > 8), 0, { hour: 8, app, visits: 1, lit_ms: 1000, light: 45, run_ms: 10, kcycles: 10, gpu_us: 5 });
  const d = await readUsage(on(u));
  assert.deepEqual(d.gaps, [{ table: 'apps', from: 8, to: 8, why: 'too long for an answer' }]);
  assert.deepEqual(d.apps, u.diary.apps.filter((a) => a.hour !== 8));
});

test('the link lost midway: what came is there, and why the rest is not', async () => {
  const u = new UsageModel();
  let n = 0;
  const d = await readUsage(async (line) => {
    if (++n > 6) throw new Error('the watch went');
    return u.run(line);
  });
  assert.equal(d.stopped, 'the watch went');
  assert.ok(d.hours.length > 0 && d.hours.length < u.diary.hours.length);
  assert.match(shortfalls(d)[0], /stopped before its end: the watch went\. What had come by then is kept/);
  // What had not come yet is missing, not empty
  assert.deepEqual(d.gaps.map((g) => g.table), TABLES);
  assert.equal(d.gaps[0].from, d.hours.at(-1).seq + 1);
  assert.deepEqual([d.gaps[1].from, d.gaps[1].to], [0, d.hours.at(-1).seq]);
  // And there is a report of it, which does not take what is missing for nothing
  const [day] = report(d).days;
  assert.ok(day.lit_ms > 0 && day.apps.left > 0);
  assert.match(words(d, day, 'cpu'), /No app is recorded in front.*The apps of \d+ of the day's \d+ records did not come/);
  // Before anything came there is nothing to keep
  await assert.rejects(readUsage(async () => { throw new Error('no answer'); }), /no answer/);
});

test('a diary just begun, one of another version, one whose watch could not store it', async () => {
  const empty = { ...usageDays(), hours: [], apps: [], threads: [], wakes: [], events: [] };
  const d = await readUsage(on(new UsageModel(empty)));
  assert.deepEqual([d.hours, d.events, d.problems, d.stopped], [[], [], [], null]);
  assert.deepEqual(report(d).days, []);
  const u = new UsageModel();
  const later = await readUsage(async (line) => {
    const r = u.run(line);
    return { ...r, output: r.output.replace('version=1', 'version=2').replace('errors=0', 'errors=3') };
  });
  assert.match(later.problems[0], /version 2, and this page knows version 1/);
  assert.match(later.problems[1], /failed 3 times to store/);
});

// ---- hours and days

test('the parts of an hour put together', () => {
  const [a, b, c] = mergeHours([
    usageHour({ seq: 7, utc: T0, flags: FLAG.EARLY, span_ms: 1200000, lit_ms: 100, wake_crown: 2, pct0: 80, pct1: 79, mv0: 4100, mv1: 4090, build: 1, extra: 5 }),
    usageHour({ seq: 8, utc: T0 + 1210, flags: FLAG.LATE | FLAG.EARLY, span_ms: 600000, lit_ms: 50, wake_crown: 1, pct0: 79, pct1: 78, mv0: 4080, mv1: 4070, build: 2, extra: 6 }),
    usageHour({ seq: 9, utc: T0 + 1830, flags: FLAG.LATE, span_ms: 1770000, pct0: 78, pct1: 77, mv0: 4060, mv1: 4050 }),
    usageHour({ seq: 10, utc: T0 + 3600 }),
    // Two parts without a clock: nothing says they are of one hour
    usageHour({ seq: 11, utc: 0, flags: FLAG.NO_CLOCK }), usageHour({ seq: 12, utc: 0, flags: FLAG.NO_CLOCK }),
  ]);
  assert.equal(a.parts.length, 3);
  // Whole again: it begins as its first part and ends as its last
  assert.deepEqual([a.flags, a.span_ms, a.lit_ms, a.wake_crown, a.extra], [0, 3570000, 150, 3, 11]);
  assert.deepEqual([a.pct0, a.pct1, a.mv0, a.mv1, a.utc, a.seq, a.build], [80, 77, 4100, 4050, T0, 7, 1]);
  assert.equal(b.parts.length, 1);
  assert.deepEqual([c.day, c.hour, c.parts.length], [null, null, 1]);
});

test('days end at the watch\'s own midnight, whatever zone the reader is in', () => {
  // 2026-12-19 22:00 UTC on, two hours ahead, then half an hour more ahead, then behind
  const at = Date.UTC(2026, 11, 19, 21) / 1000;
  const day = (utc, offset_min) => groupDays(diary([{ utc, offset_min }]))[0];
  assert.deepEqual([day(at, 120).day, day(at, 120).hours[0].hour], ['2026-12-19', 23]);
  assert.deepEqual([day(at + 3600, 120).day, day(at + 3600, 120).hours[0].hour], ['2026-12-20', 0]);
  assert.deepEqual([day(at, 330).day, day(at, 330).hours[0].hour], ['2026-12-20', 2]);
  assert.deepEqual([day(at, -600).day, day(at, -600).hours[0].hour], ['2026-12-19', 11]);
  // A flight: the same day, two zones; events in the zone of their hour, over midnight
  const d = diary([{ utc: at, offset_min: 60 }, { utc: at + 3600, offset_min: 60 }, { utc: at + 7200, offset_min: 60 }]);
  d.events = [{ seq: 0, utc: at + 7199, ms: 5000, kind: 'lit', detail: 1, extra: 0 }, { seq: 1, utc: at + 7200, ms: 5000, kind: 'lit', detail: 1, extra: 0 },
    { seq: 2, utc: 12, ms: 0, kind: 'start', detail: 1, extra: 1 }];
  const days = groupDays(d);
  assert.deepEqual(days.map((x) => [x.day, x.hours.length, x.events.map((e) => e.time)]),
    [[null, 0, [null]], ['2026-12-19', 2, ['23:59']], ['2026-12-20', 1, ['00:00']]]);
});

test('the hour that comes twice in autumn stays two, on one day', () => {
  const at = Date.UTC(2026, 9, 25, 0) / 1000;
  const d = diary([{ utc: at, offset_min: 120 }, { utc: at + 3600, offset_min: 60 }, { utc: at + 7200, offset_min: 60 }]);
  const [day] = groupDays(d);
  assert.deepEqual(day.hours.map((h) => h.hour), [2, 2, 3]);
  const r = report(d).days[0];
  assert.equal(r.clock[2].ms, 7200000);
  assert.equal(r.clock[4], null);
});

// ---- the CPU, by app

const MIN = 60000, HOUR = 3600000;
const app = (hour, id, o = {}) => ({ hour, app: id, visits: 1, lit_ms: 0, light: 0, run_ms: 0, kcycles: 0, gpu_us: 0, frames: 0, inputs: 0, tail_ms: 0, ...o });
const thread = (hour, id, kcycles, dark_kcycles = 0) => ({ hour, thread: id, kcycles, dark_kcycles });
const wake = (hour, source, deep, idle = 0) => ({ hour, source, deep, idle });

test('the apps and the rest are all the CPU did, on every day', async () => {
  const d = await readUsage(on(new UsageModel()));
  const r = report(d);
  assert.deepEqual(r.days.map((x) => x.day), ['2026-12-19', '2026-12-20', '2026-12-21']);
  assert.equal(r.orphans, 0);
  for (const x of r.days) {
    const all = sum(x.rows, (h) => h.run0_ms + h.run1_ms + h.run2_ms + h.run3_ms);
    near(x.run_ms, all);
    near(sum(x.apps.list, (a) => a.run_ms) + x.apps.rest, all, 'apps and the rest');
    near(sum(x.apps.list, (a) => a.share) + x.apps.rest / all, 1, 'shares');
    assert.ok(x.apps.rest > 0 && x.apps.list.every((a, i, l) => !i || a.run_ms <= l[i - 1].run_ms), 'ranked');
    near(sum(x.threads.list, (t) => t.share), 1, 'threads');
    const rows = cells(d, x, 'cpu');
    assert.equal(rows.length, x.apps.list.length + 1);
    assert.equal(rows.at(-1)[0], 'In the dark, or before anything was in front');
  }
  // The restarted hour is one hour of the clock
  assert.equal(r.days[1].clock[10].ms, 3590000);
  assert.ok(r.days[2].underWay && !r.days[0].underWay);
});

test('the figures of an app: per minute in front, frames a second, its own thread', () => {
  const d = diary([{ lit_ms: 10 * MIN, run0_ms: 100000, run3_ms: 100000 }], {
    apps: [app(0, 2, { lit_ms: 6 * MIN, run_ms: 90000, frames: 7200, gpu_us: 30e6 }), app(0, 1, { lit_ms: 4 * MIN, run_ms: 10000, frames: 60 }), app(0, 99, { visits: 1, lit_ms: 1 })],
    threads: [thread(0, 10, 6000, 0), thread(0, 11, 2000, 500), thread(0, 12, 1000, 1000), thread(0, 99, 1000, 0)],
  });
  const day = only(d);
  const [weather, launcher, other] = day.apps.list;
  assert.deepEqual([weather.share, launcher.share, day.apps.rest], [0.45, 0.05, 100000]);
  assert.deepEqual(weather.own, { share: 0.2, dark: 0.25 });
  // The thread called other is the threads without a name, not the app's
  assert.deepEqual([launcher.own, other.own], [null, null]);
  assert.deepEqual(cells(d, day, 'cpu').slice(0, 2), [['weather', '1 min 30 s', '45%', '15 s'], ['launcher', '10 s', '5%', '2.5 s']]);
  assert.deepEqual(cells(d, day, 'cpu', 'What the apps did').slice(0, 2), [['weather', '20', '30 s', '20%', '25%'], ['launcher', '0.3', '0 s', '–', '–']]);
  assert.match(words(d, day, 'cpu'), /has the system's work for the app in it.*Own thread is only the app's code/);
});

test('an app that worked without being in front is there, and changes no sum', () => {
  const d = diary([{ run3_ms: 9000 }], { threads: [thread(0, 11, 3000, 3000), thread(0, 12, 1000, 1000)], wakes: [wake(0, 20, 60)] });
  const day = only(d);
  assert.deepEqual([day.apps.list.length, day.apps.list[0].name, day.apps.list[0].own, day.apps.rest], [1, 'weather', { share: 0.75, dark: 1 }, 9000]);
  assert.deepEqual(cells(d, day, 'cpu')[0], ['weather', '0 s', '0%', '–']);
  // It is no app of the screen's
  assert.equal(cells(d, day, 'screen'), undefined);
});

test('hours whose rows are gone are left out and said, not taken for hours without any', () => {
  const lit = { lit_ms: 10 * MIN, run0_ms: 100000 };
  const d = diary([lit, lit, lit, { run3_ms: 1000 }], { apps: [app(1, 0, { lit_ms: 10 * MIN, run_ms: 50000 }), app(2, 0, { lit_ms: 5 * MIN, run_ms: 1 })],
    gaps: [{ table: 'apps', from: 2, to: 2, why: 'too long for an answer: only some of it came' }] });
  const day = only(d);
  // Hour 0 came without its rows, hour 2 with some; hour 3 was dark and owes none
  assert.deepEqual([day.apps.left, day.apps.all, day.apps.rest], [2, 101000, 51000]);
  assert.match(words(d, day, 'cpu'), /The apps of 2 of the day's 4 records did not come or are gone from the watch\. Those records are left out/);
  // The hour under way goes on between its row and its apps'
  const late = only(diary([{ lit_ms: 1000, run0_ms: 100, flags: FLAG.UNDER_WAY }], { apps: [app(0, 0, { lit_ms: 1500, run_ms: 150 })] }));
  assert.deepEqual([late.apps.rest, late.apps.list[0].share], [0, 1]);
});

// ---- the screen

test('why the screen stayed lit: only what the inputs, the end and the time after the last input show', () => {
  const lit = (ms, extra, end, tail_ms) => whyLit({ kind: 'lit', ms, detail: 4, extra, end, tail_ms });
  assert.equal(lit(5 * MIN, 0, 1, 5 * MIN), 'nothing was done for 5 min; the timeout ended it');
  assert.equal(lit(5 * MIN, 1, 1, 4 * MIN), 'after 1 input nothing was done for 4 min; the timeout ended it');
  assert.equal(lit(40000, 0, 2, 40000), 'nothing was done for 40 s; the lowered wrist ended it');
  assert.equal(lit(5 * MIN, 40, 1, 10000), 'kept lit by 40 inputs; the timeout ended it 10 s after the last');
  assert.equal(lit(5 * MIN, 40, 2, 10000), 'kept lit by 40 inputs; the lowered wrist ended it 10 s after the last');
  assert.equal(lit(5 * MIN, 40, 0, 10000), 'kept lit by 40 inputs; what ended it is not known');
  assert.equal(lit(5 * MIN, 0, 0, 5 * MIN), 'not known, nor what ended it');
  // Two inputs account for a minute, not for five; with a timeout of two minutes they would
  assert.equal(lit(10000 + 2 * limits.INPUT_KEEPS_MS, 2, 1, 10000), 'kept lit by 2 inputs; the timeout ended it 10 s after the last');
  assert.equal(lit(5 * MIN, 2, 1, 10000), 'not known, as 2 inputs do not account for so long');
  assert.equal(lit(5 * MIN, 2, 1, 2 * MIN), 'kept lit by 2 inputs; the timeout ended it 2 min after the last');
  assert.match(whyLit({ kind: 'lit', ms: 5 * MIN, detail: 4, extra: 40 }), /^not known, as what ended it is not recorded by this version$/);
});

test('the longest times lit: ten of them, with what was in front inside each', () => {
  const d = diary([{ lit_ms: 60 * MIN }], { apps: [app(0, 0, { lit_ms: 60 * MIN })] });
  const lit = (at, ms, o = {}) => ({ utc: T0 + at, ms, kind: 'lit', detail: 1, extra: 0, end: 1, tail_ms: ms, ...o });
  const front = (at, ms, detail) => ({ utc: T0 + at, ms, kind: 'front', detail, extra: 0, end: 0, tail_ms: 0 });
  d.events = [front(100, 20000, 0), front(120, 70500, 2), front(190, 9000, 0), lit(100, 99500, { extra: 9, tail_ms: 10000 }),
    // The next one begins within the second in which that one ended
    front(199, 8000, 1), lit(199, 8000), ...Array.from({ length: 12 }, (_, i) => lit(400 + i * 60, 5000 + i))].map((e, seq) => ({ seq, ...e }));
  const day = only(d);
  assert.equal(day.longest.length, limits.LONGEST);
  assert.deepEqual(day.longest.slice(0, 3).map((x) => x.event.ms), [99500, 8000, 5011]);
  assert.deepEqual(day.longest[0].front, [{ name: 'weather', ms: 70500 }, { name: 'face', ms: 29000 }]);
  assert.deepEqual(day.longest[1].front, [{ name: 'launcher', ms: 8000 }]);
  assert.deepEqual(cells(d, day, 'screen', 'Longest lit')[0], ['00:01', '1 min 40 s',
    'Turned on by the crown, 9 inputs. In front: weather 1 min 11 s and face 29 s. Why it stayed lit: kept lit by 9 inputs; the timeout ended it 10 s after the last.']);
  assert.match(cells(d, day, 'screen', 'Longest lit')[2][2], /In front: not recorded\./);
});

test('no app is ever told as a cause', async () => {
  const d = await readUsage(on(new UsageModel()));
  const names = Object.values(d.names.app);
  const r = report(d);
  const said = [];
  for (const x of r.days) {
    for (const [,, text] of cells(d, x, 'screen', 'Longest lit')) {
      const [, before, why] = /^(.*)Why it stayed lit: (.*)$/.exec(text);
      said.push(why);
      assert.ok(!names.some((n) => why.includes(n)), why);
      assert.ok(before.includes('In front: '));
    }
    const o = outline(d, x);
    assert.match(words(d, x, 'screen'), /In front is what was shown, not what kept the screen lit/);
    assert.match(words(d, x, 'wakes'), /What ran in the dark.*not what woke the CPU/);
    // A thread is a source only by its own wait
    for (const [name] of cells(d, x, 'wakes')) assert.ok(/'s own timed wait$|^Interrupt of |^A timer, whose is not known$|^Several at once$|^Not known/.test(name), name);
    assert.doesNotMatch([...o.findings, ...o.parts.map(wordsOf)].join(' '), /caused by|because of|due to|responsible|culprit|to blame/i);
  }
  assert.ok(said.some((s) => s.startsWith('kept lit by')) && said.some((s) => s.startsWith('nothing was done')) && said.some((s) => s.startsWith('not known')));
});

// ---- what woke it

test('the sources of wakes in plain words, their number and share, and each hour of dark', () => {
  const d = diary([{ lit_ms: 30 * MIN, supply_ms: 0 }, { span_ms: 30 * MIN }, {}], { apps: [app(0, 0, { lit_ms: 30 * MIN })], wakes: [
    wake(0, 20, 100, 10), wake(1, 20, 10), wake(2, 20, 0), ...[21, 22, 23, 24, 25, 26, 27, 28].map((id, i) => wake(2, id, 28 - i)), wake(2, 30, 4), wake(2, 31, 3), wake(2, 32, 1, 1)] });
  const w = only(d).wakes;
  assert.equal(w.dark, 2 * HOUR);
  assert.deepEqual(w.list.map((x) => x.name), ["system's own timed wait", 'Interrupt of Bluetooth', 'Interrupt of the crown', 'Interrupt of the lower key', 'Interrupt of the touch controller',
    'Interrupt of the motion sensor', 'Interrupt of the charger', 'Interrupt of gpio@500a0000', 'A timer, whose is not known', 'Several at once', 'Not known']);
  assert.deepEqual([w.list[0].deep, w.list[0].idle, w.list[0].hourly], [110, 10, 60]);
  assert.equal(w.all, 120 + 196 + 9);
  // The radio's core wakes the CPU by its own line, or by a message in the mailbox
  assert.equal(w.list[1].n, 28 + 21);
  near(w.unknown, 9 / w.all);
  near(sum(w.list, (x) => x.share), 1);
  const day = only(d);
  assert.deepEqual(cells(d, day, 'wakes')[0], ["system's own timed wait", '110', '10', '37%', '60']);
  assert.match(words(d, day, 'wakes'), /woke 325 times in 2 h of dark, 163 an hour\. The cause of 2\.8% of the wakes is not known\./);
});

test('unknown stays unknown, and is said loud when it is over a third', () => {
  const with_ = (...wakes) => { const d = diary([{}], { wakes }); return [d, only(d)]; };
  let [d, day] = with_(wake(0, 20, 60), wake(0, 30, 10), wake(0, 31, 10), wake(0, 32, 9), wake(0, 99, 1), wake(0, 77, 1));
  near(day.wakes.unknown, 31 / 91);
  const warned = (x) => outline(d, x).parts.find((p) => p.key === 'wakes').blocks.filter((b) => b.warn).map((b) => b.warn);
  assert.match(warned(day)[0], /^The cause of 34% of the wakes is not known\./);
  assert.ok(findings(day).some((t) => /^The cause of 34% of 91 wakes in the dark is not known\.$/.test(t)));
  // The wakes whose name found no room, and those with an id nobody named, are of no known cause
  assert.ok(day.wakes.list.some((x) => x.name === 'Not known: the watch had no room for its name' && x.n === 2 && !x.known));
  [d, day] = with_(wake(0, 20, 60), wake(0, 30, 30));
  assert.deepEqual([warned(day), day.findings], [[], undefined]);
  assert.ok(!findings(day).some((t) => /not known/.test(t)));
  assert.match(words(d, day, 'wakes'), /The cause of 33% of the wakes is not known/);
});

test('hours whose wakes are gone do not count as dark without a wake', () => {
  const d = diary([{}, {}, { flags: FLAG.UNDER_WAY, span_ms: 60000 }], { wakes: [wake(1, 20, 60)] });
  const day = only(d);
  // The minute under way may well have none yet
  assert.deepEqual([day.wakes.left, day.wakes.dark, Math.round(day.wakes.hourly)], [1, HOUR + 60000, 59]);
  assert.match(words(d, day, 'wakes'), /The wakes of 1 of the day's 3 records/);
});

test('what ran in the dark: the busiest, the others as one, by their cycles there', () => {
  const names = { ...NAMES, thread: Object.fromEntries(Array.from({ length: 12 }, (_, i) => [i, `t${i}`])) };
  const d = diary([{}], { names, wakes: [wake(0, 20, 60)], threads: Array.from({ length: 12 }, (_, i) => thread(0, i, 100000, i * 1000)) });
  const rows = cells(d, only(d), 'wakes', 'What ran in the dark');
  assert.deepEqual([rows.length, rows[0], rows.at(-1)], [limits.TOP_THREADS + 1, ['t11', '11', '17%'], ['3 more', '6.0', '9.1%']]);
});

// ---- raises

test('raises that lit the screen without an input: number, share, time, and no more than that', () => {
  const d = diary([{ lit_ms: 10 * MIN, raises: 30, wake_wrist: 20, unused: 15, unused_ms: 3 * MIN }], { apps: [app(0, 0, { lit_ms: 10 * MIN })] });
  const day = only(d);
  assert.deepEqual(cells(d, day, 'raises').map((r) => r.slice(1)), [['30', ''], ['20', '67%'], ['15', '75%']]);
  assert.match(words(d, day, 'raises'), /lit the screen for 3 min in all, 30% of the time it was lit.*glance at the time looks the same.*the most that can have been in vain/);
  assert.ok(findings(day).includes('The wrist lit the screen 15 times without an input, of 20, 3 min in all.'));
  const few = only(diary([{ dark_deep_ms: HOUR, wake_wrist: 20, unused: limits.MANY_UNUSED - 1, unused_ms: MIN }]));
  assert.deepEqual(findings(few), []);
  assert.match(words(d, only(diary([{}])), 'raises'), /No raise of the wrist is recorded/);
});

// ---- deep sleep

test('deep sleep is a share of the dark, and what of it was with the screen lit does not count', () => {
  const d = diary([{ lit_ms: 30 * MIN, dark_deep_ms: 27 * MIN, deep_n: 5 }, { dark_deep_ms: HOUR, deep_n: 60 }, { lit_ms: 30 * MIN, deep_ms: 29 * MIN, dark_deep_ms: 28 * MIN }]);
  const day = only(d);
  near(day.deep.share, 115 / 120);
  assert.equal(darkMs(d.hours[2]), 30 * MIN);
  near(day.clock[2].deep.share, 28 / 30);
  assert.match(words(d, day, 'deep'), /In deep sleep for 95\.8% of 2 h dark\. The time lit is not in it\./);
  assert.deepEqual(day.clock.slice(0, 4).map((c) => c?.state), ['fine', 'fine', 'fine', undefined]);
  const never = diary([{ lit_ms: HOUR }]);
  assert.match(words(never, only(never), 'deep'), /never dark/);
});

test('an hour is low under 90 percent of at least 10 min of dark', () => {
  const at = (dark, part_) => ({ lit_ms: HOUR - dark, dark_deep_ms: dark * part_ });
  const d = diary([at(HOUR, limits.LOW_DEEP), at(HOUR, limits.LOW_DEEP - 0.001), at(limits.LEAST_DARK_MS, 0.5), at(limits.LEAST_DARK_MS - 1, 0.5), at(HOUR, 0.995)]);
  assert.deepEqual(only(d).clock.slice(0, 5).map((c) => c.state), ['fine', 'low', 'low', 'short', 'fine']);
  assert.match(findings(only(d))[0], /^Deep sleep was low in 2 hours, the lowest from 02:00 to 03:00: 50% of 10 min dark\.$/);
  assert.match(words(d, only(d), 'deep'), /2 of 4 hours with at least 10 min of dark were low, under 90%/);
  const fine = diary([at(HOUR, 0.93)]);
  assert.match(words(fine, only(fine), 'deep'), /No hour was low/);
});

test('a low hour: the light waits by reason, the CPU, and what else there was, not as a cause', () => {
  const d = diary([{ lit_ms: 10 * MIN, dark_deep_ms: 30 * MIN, run0_ms: 3 * MIN, supply_ms: 5 * MIN, wait_radio_ms: 10 * MIN, wait_timer_ms: 5 * MIN, wait_device_ms: 2 * MIN, wait_cost_ms: MIN, wait_other_ms: 30000,
    conn_idle_ms: 20 * MIN, conn_fast_ms: MIN, adv_fast_ms: 2000, motion_ms: 4 * MIN, flash_written: 7, wake_crown: 2, wake_wrist: 1 }], {
    apps: [app(0, 0, { lit_ms: 10 * MIN, run_ms: 90000 })],
    events: [{ seq: 0, utc: T0 + 60, ms: 0, kind: 'start', detail: 1, extra: 2, end: 0, tail_ms: 0 }, { seq: 1, utc: T0 + 90, ms: 0, kind: 'clock', detail: 0, extra: 5, end: 0, tail_ms: 0 }] });
  const { item } = outline(d, only(d)).parts.find((p) => p.key === 'deep').blocks.find((b) => b.item);
  assert.deepEqual(item, { title: '00:00 to 01:00, 60% of 50 min dark', lines: [
    "Out of deep sleep for 20 min. Light waits: 10 min, the radio's core was at work; 5 min, the next deadline was too near; 2 min, a device or a lock held it, which one is not recorded; 1 min, going there would have cost more than it saved; 30 s, no reason recorded. The CPU was awake for 1 min 30 s.",
    'Meanwhile: on external power for 5 min, connected for 21 min, advertising fast for 2 s, the motion sensor streaming for 4 min, 7 flash pages written, 1 restart, 1 change of the clock, the screen came on 3 times.'] });
  assert.match(words(d, only(d), 'deep'), /Meanwhile is what else is recorded of the hour\. It need not be the cause\./);
  // Only so many are told in full, those that lost the most, by the clock
  const many = diary(Array.from({ length: 12 }, (_, i) => ({ dark_deep_ms: (40 + i) * MIN })));
  const told = outline(many, only(many)).parts.find((p) => p.key === 'deep').blocks.filter((b) => b.item).map((b) => b.item.title.slice(0, 5));
  assert.deepEqual(told, ['00:00', '01:00', '02:00', '03:00', '04:00', '05:00', '06:00', '07:00']);
  assert.equal(told.length, limits.MOST_LOW);
});

// ---- what is worth a look

test('findings: none on a quiet day, five at most, each by its limit and with its number', () => {
  const quiet = (o, x = {}) => findings(only(diary([{ dark_deep_ms: HOUR, ...o }], x)));
  assert.deepEqual(quiet({}, { wakes: [wake(0, 20, 60)] }), []);
  const front = (o) => quiet({ lit_ms: 10 * MIN, dark_deep_ms: 50 * MIN }, { apps: [app(0, 0, { lit_ms: 10 * MIN, ...o })] });
  assert.deepEqual(front({ tail_ms: 5 * MIN, run_ms: 5 * MIN - 1 }), []);
  assert.deepEqual(front({ tail_ms: 5 * MIN + 1000 }), ['After the last input the screen stayed lit for 5 min 1 s in all, 50% of the time it was lit.']);
  assert.deepEqual(front({ run_ms: 5 * MIN }), ['The CPU was awake for 50% of the 10 min with face in front.']);
  assert.deepEqual(quiet({}, { wakes: [wake(0, 21, limits.OFTEN_WAKES - 1), wake(0, 20, 60)] }), []);
  assert.deepEqual(quiet({}, { wakes: [wake(0, 21, limits.OFTEN_WAKES), wake(0, 20, 60)] }), ['Interrupt of Bluetooth: 120 wakes in an hour of dark.']);
  // Too few to speak of shares
  assert.deepEqual(quiet({}, { wakes: [wake(0, 32, limits.LEAST_WAKES - 1)] }), []);
  const lit = (tail_ms) => quiet({}, { events: [{ seq: 0, utc: T0, ms: 3 * MIN, kind: 'lit', detail: 1, extra: 1, end: 1, tail_ms }] });
  assert.deepEqual(lit(limits.LONG_IDLE_MS - 1), []);
  assert.deepEqual(lit(limits.LONG_IDLE_MS), ['The screen stayed lit for 1 min after the last input, turned on at 00:00.']);
  const all = quiet({ dark_deep_ms: 1, lit_ms: 10 * MIN, wake_wrist: 20, unused: 20 }, { apps: [app(0, 0, { lit_ms: 10 * MIN, tail_ms: 9 * MIN, run_ms: 9 * MIN })], wakes: [wake(0, 21, 200), wake(0, 32, 200)],
    events: [{ seq: 0, utc: T0, ms: 3 * MIN, kind: 'lit', detail: 1, extra: 1, end: 1, tail_ms: 2 * MIN }] });
  assert.equal(all.length, limits.FINDINGS);
  assert.ok(all.every((t) => /\d/.test(t)));
});

test('every limit is told with its reason', () => {
  const source = readFileSync(new URL('../src/usage-report.js', import.meta.url), 'utf8');
  const names = Object.entries(limits).filter(([, v]) => typeof v === 'number').map(([k]) => k);
  assert.ok(names.length >= 20);
  // A comment above each, or above the ones that it is told together with
  const block = source.slice(source.indexOf('// ---- the limits'), source.indexOf('// ---- sums'));
  for (const k of names) assert.ok(block.includes(k), `${k} is not with the others`);
  assert.doesNotMatch(block, /\n\nexport const/);
});

// ---- how long each was at work

test('times at work are told as times: part of the time, never of the battery', async () => {
  const d = diary([{ lit_ms: 6 * MIN, light: 360 * 40, run0_ms: MIN, run2_ms: 2 * MIN, gpu_us: 36e6, conn_idle_ms: 30 * MIN, sent: 90, frames: 3 }, {}],
    { summary: { sources: ['panel', 'gpu', 'connection', 'sent', 'frames'] }, apps: [app(0, 0, { lit_ms: 6 * MIN })] });
  const rows = cells(d, only(d), 'work');
  assert.deepEqual(rows, [['Screen lit, at 40% of its brightness', '6 min', '5%'], ['Graphics unit', '36 s', '0.5%'], ['CPU awake', '3 min', '2.5%'],
    ['CPU awake at 240 MHz', '1 min', '0.8%'], ['CPU awake at 48 MHz', '2 min', '1.7%'], ['Bluetooth connected, idle', '30 min', '25%'], ['Bluetooth connected, fast', '0 s', '0%']]);
  assert.deepEqual(cells(d, only(d), 'work', 'How often'), [['Frames written to the screen', '3', '1.5'], ['Bluetooth packets sent', '90', '45']]);
  const text = words(d, only(d), 'work');
  assert.match(text, /These are times, not shares of the battery\. The watch cannot measure its current/);
  // A source the watch never named is no 0
  assert.match(text, /Nothing has been told of these since the watch started: .*Vibration motor.*Either they were not at work, or this build does not count them/);
  const full = await readUsage(on(new UsageModel()));
  assert.doesNotMatch(words(full, report(full).days[0], 'work'), /Nothing has been told/);
});

// ---- not recorded

test('what an older version does not record is said, and is no 0', async () => {
  const d = await readUsage(on(new UsageModel(undefined, OLD_USAGE)));
  const r = report(d);
  const day = r.days[0];
  const o = outline(d, day);
  for (const [key, what] of [['cpu', 'the frames of an app and the cycles of a thread in the dark'], ['screen', 'the inputs of an app and the time lit after the last input'],
    ['wakes', 'what woke the CPU'], ['wakes', 'the cycles of a thread in the dark'], ['raises', 'how long the screen was lit without an input'], ['deep', 'deep sleep in the dark and why the CPU waited lightly']]) {
    assert.ok(wordsOf(o.parts.find((p) => p.key === key)).includes(`Not recorded by this version: ${what}.`), `${key}: ${what}`);
  }
  assert.ok(cells(d, day, 'cpu', 'What the apps did').every((x) => x[1] === '–' && x[4] === '–'));
  assert.ok(cells(d, day, 'screen').every((x) => x[3] === '–' && x[4] === '–'));
  assert.equal(cells(d, day, 'wakes'), undefined);
  assert.ok(cells(d, day, 'screen', 'Longest lit').every((x) => /Why it stayed lit: not known, as what ended it is not recorded by this version\.$/.test(x[2])));
  // What it does record is all there
  assert.deepEqual([day.raises.unused > 0, day.raises.ms, day.wakes], [true, null, null]);
  assert.equal(day.deep.share, null);
  assert.deepEqual([r.versions.versions, r.versions.why], [[], 'Which version ran is not recorded by this version.']);
});

test('a diary read from the watch before all this, and saved: loaded and reported', () => {
  // Two of its hours: the first after a start, on the charger
  const hour = (o) => { const h = usageHour(o); for (const k of ['unused_ms', 'dark_deep_ms', 'wait_timer_ms', 'wait_radio_ms', 'wait_device_ms', 'wait_cost_ms', 'wait_other_ms', 'build']) delete h[k]; return h; };
  const text = JSON.stringify({ format: 'janus-usage', read: '2026-12-23T11:05:56.400Z', summary: { version: 1, session: 401, sources: ['panel', 'supply'] },
    names: { app: { 0: 'face', 4: 'hello3' }, thread: { 5: 'hello3', 11: 'gui', 26: 'idle' }, rate: { 0: '240000000', 3: '24000000' } },
    hours: [hour({ seq: 0, utc: 1798022433, flags: 3, span_ms: 93859, mv0: 4319, mv1: 4320, pct0: 100, pct1: 100, supply_ms: 93386, lit_ms: 32557, light: 2018, frames: 284, run0_ms: 7838, run3_ms: 2615, idle_ms: 37904, deep_ms: 45227, deep_n: 2, wake_crown: 1, wake_other: 1 }),
      hour({ seq: 1, utc: 1798022520, flags: 1, span_ms: 1079984, mv0: 4320, mv1: 4320, pct0: 100, pct1: 100, supply_ms: 1079984, run0_ms: 218, run3_ms: 946, idle_ms: 75637, deep_ms: 1003181, deep_n: 61, conn_idle_ms: 117945, conn_fast_ms: 54301 })],
    apps: [{ hour: 0, app: 0, visits: 1, lit_ms: 5507, light: 341, run_ms: 1168, kcycles: 236302, gpu_us: 164976 }, { hour: 0, app: 4, visits: 2, lit_ms: 25596, light: 1586, run_ms: 6486, kcycles: 1068004, gpu_us: 1671354 }],
    threads: [{ hour: 0, thread: 5, kcycles: 60 }, { hour: 0, thread: 11, kcycles: 1317223 }, { hour: 1, thread: 26, kcycles: 44627 }],
    events: [{ seq: 7, utc: 1798022434, ms: 22592, kind: 'lit', detail: 0, extra: 18 }], gaps: [], problems: [], stopped: null });
  const d = loadUsage(text);
  assert.deepEqual([d.wakes, d.names.build], [null, {}]);
  const day = only(d);
  assert.deepEqual(day.apps.list.map((a) => a.name), ['hello3', 'face']);
  assert.equal(day.deep.share, null);
  assert.match(words(d, day, 'deep'), /^Not recorded by this version: deep sleep in the dark and why the CPU waited lightly\.$/m);
  assert.equal(day.battery.fall, null);
  assert.match(words(d, day, 'work'), /CPU awake at 24 MHz/);
});

// ---- two versions

// Records of one version, one after the other from the hour given, on the battery and dark but for o
const nights = (build, from, n, o = {}) => Array.from({ length: n }, (_, i) => {
  const more = typeof o === 'function' ? o(i) : o;
  return { seq: from + i, utc: T0 + (from + i) * 3600, build, dark_deep_ms: 3580000, run3_ms: 14000, pct0: 90 - i, pct1: 89 - i, ...more };
});
const both = (a, b, o = {}) => diary([...nights(0, 0, a.length ?? a, a.of), ...nights(1, 100, b.length ?? b, b.of)], o);
const group = (v, title) => v.groups.find((g) => g.title === title);
const verdicts = (v, title) => Object.fromEntries(group(v, title).figures.map((f) => [f.name, f.verdict]));

test('quartiles: of equal weights, of unequal ones, of one value, of none', () => {
  const equal = (...v) => v.map((x) => [x, 1]);
  assert.deepEqual([0.25, 0.5, 0.75].map((q) => quantile(equal(4, 1, 3, 2), q)), [1.5, 2.5, 3.5]);
  assert.deepEqual([quantile(equal(7), 0.25), quantile([], 0.5)], [7, null]);
  // A long night weighs more than a short one
  assert.ok(quantile([[1, 100], [9, 1]], 0.5) < 1.1 && quantile([[1, 1], [9, 1]], 0.5) === 5);
});

test('the versions are told in the order they last ran, and the last two compared', () => {
  // Back to A after B: A is now the last
  const d = diary([...nights(0, 0, 2), ...nights(1, 2, 2), ...nights(2, 4, 2), ...nights(0, 6, 1)]);
  let v = compare([d]);
  assert.deepEqual([v.versions.map((x) => x.name), v.before.name, v.now.name], [['B', 'C', 'A'], 'C', 'A']);
  v = compare([d], { before: 'A', now: 'B' });
  assert.deepEqual([v.before.name, v.now.name], ['A', 'B']);
  assert.throws(() => compare([d], { now: 'D' }), /no version D, only B, C and A/);
  assert.match(compare([d], { now: 'B' }).why, /no version before B/);
  assert.match(compare([diary(nights(0, 0, 2))]).why, /There is no version before A to compare it with/);
  assert.equal(compare([diary([])]).why, 'No version is recorded.');
  // Several versions whose names found no room are not one
  assert.deepEqual(compare([diary(nights(99, 0, 2), { names: { ...NAMES, build: { 99: 'other' } } })]).versions, []);
});

test('standby: worse and better only where the middle halves do not meet', () => {
  const wakes = [...Array(8).keys()].flatMap((i) => [wake(i, 20, 60 + i), wake(100 + i, 20, 90 + i)]);
  const v = compare([both(8, { length: 8, of: (i) => ({ dark_deep_ms: 3400000 + i, run3_ms: 9000 }) }, { wakes })]);
  assert.deepEqual(verdicts(v, 'Standby, not connected'), { 'Deep sleep of the dark': 'worse', 'Wakes, an hour': 'worse', 'CPU awake, an hour': 'better', 'Battery, an hour': 'same' });
  const [deep, woke] = group(v, 'Standby, not connected').figures;
  assert.deepEqual([deep.before, deep.now, deep.text], ['99.4%', '94.4%', 'worse: middle half 99.4% before, 94.4% now']);
  assert.equal(woke.text, 'worse: middle half 62 to 66 before, 92 to 96 now');
  // The middle halves meet: the medians may differ as they like
  const spread = compare([both({ length: 8, of: (i) => ({ run3_ms: 10000 + i * 1000 }) }, { length: 8, of: (i) => ({ run3_ms: 13000 + i * 1000 }) })]);
  const cpu = group(spread, 'Standby, not connected').figures[2];
  assert.deepEqual([cpu.verdict, cpu.before, cpu.now], ['same', '14 s', '17 s']);
  assert.match(cpu.text, /^no difference shown: middle half 12 s to 16 s before, 15 s to 19 s now$/);
  // Nor is a small change told, however alike the hours are
  const told = (of) => { const f = verdicts(compare([both(8, { length: 8, of })]), 'Standby, not connected'); return [f['CPU awake, an hour'], f['Deep sleep of the dark']]; };
  assert.deepEqual(told({ run3_ms: 14000 * (1 + limits.LEAST_CHANGE) - 1, dark_deep_ms: 3580000 - HOUR * limits.LEAST_DEEP_CHANGE + 1 }), ['same', 'same']);
  assert.deepEqual(told({ run3_ms: 14000 * (1 + limits.LEAST_CHANGE) + 1, dark_deep_ms: 3580000 - HOUR * limits.LEAST_DEEP_CHANGE - 1 }), ['worse', 'worse']);
});

test('standby: only whole dark records on the battery, and connected ones apart', () => {
  const odd = [{ supply_ms: 1 }, { lit_ms: 36000 }, { span_ms: limits.LEAST_RECORD_MS - 1 }, { flags: FLAG.UNDER_WAY }, { conn_idle_ms: HOUR / 2 }, { pct0: 255 }];
  const none = compare([both({ length: odd.length, of: (i) => odd[i] }, 8)]);
  assert.match(group(none, 'Standby, not connected').refused, /^not enough evidence: no such record of A$/);
  const v = compare([both(8, { length: 8, of: { conn_idle_ms: HOUR } })]);
  assert.match(group(v, 'Standby, not connected').refused, /no such record of B$/);
  assert.match(group(v, 'Standby, connected').refused, /no such record of A$/);
});

test('too little evidence is said with what is missing, and nothing is told from it', () => {
  const v = compare([both(3, { length: 8, of: { dark_deep_ms: 1000 } })]);
  for (const f of group(v, 'Standby, not connected').figures.slice(0, 1)) assert.equal(f.text, 'not enough evidence: A has 3 of the 4 records needed');
  // Their hours are in the table, but no verdict
  assert.ok(!v.groups.some((g) => g.figures.some((f) => ['worse', 'better'].includes(f.verdict))));
  const battery = group(v, 'Standby, not connected').figures.at(-1);
  assert.equal(battery.text, 'not enough evidence: A has 3 h of the 8 h needed and a fall of 3% of the 5% needed');
  // Wakes that did not come are no wakes at all
  assert.match(group(compare([both(8, 8)]), 'Standby, not connected').figures[1].text, /A has 0 of the 4 records needed/);
});

test('the battery: whole percents over whole stretches', () => {
  // 1% an hour before; 2% now, for ten hours each
  const fast = { length: 10, of: (i) => ({ pct0: 90 - 2 * i, pct1: 88 - 2 * i }) };
  let f = group(compare([both(10, fast)]), 'Standby, not connected').figures.at(-1);
  assert.deepEqual([f.before, f.now, f.verdict, f.text], ['1.00%', '2.00%', 'worse', 'worse: middle half 0.90% to 1.10% before, 1.90% to 2.10% now']);
  // 6% and 7% in ten hours are not told apart by a gauge of whole percents
  const slow = (n) => ({ length: 10, of: (i) => ({ pct0: 90 - Math.min(i, n), pct1: 90 - Math.min(i + 1, n) }) });
  f = group(compare([both(slow(6), slow(7))]), 'Standby, not connected').figures.at(-1);
  assert.deepEqual([f.before, f.now, f.verdict], ['0.60%', '0.70%', 'same']);
  // A fall of 4 says nothing yet
  f = group(compare([both(slow(4), slow(7))]), 'Standby, not connected').figures.at(-1);
  assert.equal(f.text, 'not enough evidence: A has a fall of 4% of the 5% needed');
});

test('a stretch ends where an hour is lost, a gauge does not read or the battery rose', () => {
  const count = (rows) => stretches(diary(rows).hours).length;
  const row = (seq, pct0, o = {}) => ({ seq, utc: T0 + seq * 3600, pct0, pct1: pct0 - 1, ...o });
  assert.equal(count([row(0, 90), row(1, 89), row(2, 88)]), 1);
  assert.equal(count([row(0, 90), row(2, 88)]), 2);
  // Off for three hours: numbered on, but not at once after it
  assert.equal(count([row(0, 90), row(1, 80, { utc: T0 + 4 * 3600 })]), 2);
  assert.equal(count([row(0, 90), row(1, 0, { pct1: 0, mv0: 0, mv1: 0 }), row(2, 88)]), 2);
  assert.equal(count([row(0, 90), row(1, 255), row(2, 88)]), 2);
  assert.equal(count([row(0, 70), row(1, 95)]), 2);
  assert.equal(count([row(0, 90), row(1, 89, { flags: FLAG.NO_CLOCK, utc: 0 })]), 1);
  assert.equal(count([row(0, 90), row(1, 89, { supply_ms: 1 }), row(2, 88)]), 2);
  // A restart does not end it
  assert.equal(count([row(0, 90, { span_ms: 1800000, flags: FLAG.EARLY }), row(1, 89, { utc: T0 + 1830, span_ms: 1770000, flags: FLAG.LATE })]), 1);
  // The day's fall is the sum of its stretches', a charge between them or not
  const day = only(diary([row(0, 60, { pct1: 54 }), row(1, 54, { pct1: 90, supply_ms: 1000 }), row(2, 90, { pct1: 87 })]));
  assert.deepEqual(day.battery, { from: 60, to: 87, supply_ms: 1000, fall: 9 });
});

test('in use: an app that both had in front for five minutes, by what it did there', () => {
  const lit = { length: 6, of: { lit_ms: 4 * MIN, light: 240 * 40, dark_deep_ms: 50 * MIN } };
  const rows = (from, run_ms, frames, tail_ms) => Array.from({ length: 6 }, (_, i) => app(from + i, 2, { lit_ms: 2 * MIN, run_ms: run_ms + i, frames, tail_ms }));
  const short = [app(0, 1, { lit_ms: MIN }), app(100, 1, { lit_ms: 20 * MIN }), app(101, 0, { lit_ms: MIN })];
  const v = compare([both(lit, lit, { apps: [...rows(0, 20000, 1200, 30000), ...rows(100, 40000, 2400, 30000), ...short] })]);
  assert.deepEqual(verdicts(v, 'In use: weather'), { 'CPU awake, a minute': 'worse', 'Frames, a second': 'more', 'Lit after the last input': 'same' });
  assert.deepEqual(group(v, 'In use: weather').figures.map((f) => [f.before, f.now]), [['10 s', '20 s'], ['10', '20'], ['25%', '25%']]);
  assert.equal(group(v, 'In use: other apps').refused, 'not enough evidence: not in front for 5 min with both versions: launcher and face');
  // Enough time, but in too few records
  const once = compare([both(lit, lit, { apps: [app(0, 2, { lit_ms: 6 * MIN }), app(100, 2, { lit_ms: 6 * MIN })] })]);
  assert.match(group(once, 'In use: weather').figures[0].text, /A has 1 of the 4 records needed and B has 1 of the 4/);
});

test('all day on the battery: only for days that were alike, with both numbers where not', () => {
  const used = (lit_ms, light, step = 1) => ({ length: 10, of: (i) => ({ lit_ms, light: (lit_ms / 1000) * light, pct0: 90 - step * i, pct1: 90 - step * (i + 1) }) });
  const title = 'All day on the battery';
  let g = group(compare([both(used(8 * MIN, 40), used(6 * MIN, 50, 2))]), title);
  assert.deepEqual([g.refused, g.figures[0].verdict], [null, 'worse']);
  assert.equal(g.note, 'Lit for 13% of the time before and 10% now, connected for 0% and 0%.');
  g = group(compare([both(used(8 * MIN, 40), used(5 * MIN, 40, 2))]), title);
  assert.deepEqual([g.refused, g.figures], ['not comparable: the screen was lit for 13% of the time before and 8.3% now', []]);
  g = group(compare([both(used(8 * MIN, 40), used(8 * MIN, 51, 2))]), title);
  assert.equal(g.refused, 'not comparable: its mean brightness was 40% before and 51% now');
  g = group(compare([both({ length: 4, of: { supply_ms: 5 } }, 4)]), title);
  assert.equal(g.refused, 'not enough evidence: no such record of A');
});

test('two diaries: an hour in both counts once, an unnamed version is one of its own', async () => {
  const old = diary(nights(0, 0, 5));
  // Read again later: A's last hour had been under way
  old.hours[4].span_ms = 600000;
  const later = both(5, 5);
  // The same name by another id, as another watch's table of names has it
  later.names = { ...NAMES, build: { 0: 'A', 1: 'B' } };
  const v = compare([old, later]);
  assert.deepEqual(v.versions.map((x) => [x.name, x.rows.length, x.ms]), [['A', 5, 5 * HOUR], ['B', 5, 5 * HOUR]]);
  const unnamed = await readUsage(on(new UsageModel(undefined, OLD_USAGE)), { now: new Date('2026-12-22T08:00:00Z') });
  const w = compare([unnamed, diary(nights(1, 200, 8, { dark_deep_ms: 3582000 }))]);
  assert.deepEqual([w.before.name, w.now.name], ['an unnamed version (read 2026-12-22 08:00)', 'B']);
  const [deep, wakes] = group(w, 'Standby, not connected').figures;
  assert.equal(deep.verdict, 'unrecorded');
  assert.equal(wakes.text, 'not recorded by an unnamed version (read 2026-12-22 08:00)');
});

// ---- as text, files and elements

test('numbers in words', () => {
  assert.deepEqual([0, 400, 42000, 185000, 180000, 2880000, 25500000, 7200000].map(duration),
    ['0 s', '<1 s', '42 s', '3 min 5 s', '3 min', '48 min', '7 h 5 min', '2 h']);
  assert.deepEqual([null, 0, 0.0001, 0.034, 0.0996, 0.5, 0.9, 0.93, 0.995, 0.9999, 1].map(share), ['–', '0%', '<0.1%', '3.4%', '10%', '50%', '90%', '93%', '99.5%', '>99.9%', '100%']);
  assert.equal(dayName('2026-12-21'), 'Monday 21 December 2026');
  const d = diary([]);
  const said = (kind, detail, extra, end) => eventText(d, { kind, detail, extra, end });
  assert.equal(said('lit', 4, 0), 'Screen on, by a raise of the wrist; no input');
  assert.equal(said('lit', 1, 1, 1), 'Screen on, by the crown; 1 input; ended by the timeout');
  assert.equal(said('lit', 2, 3, 2), 'Screen on, by the lower key; 3 inputs; ended by the lowered wrist');
  assert.equal(said('lit', 9, 3, 0), 'Screen on, by source 9; 3 inputs');
  assert.equal(said('front', 1, 0), 'In front: launcher');
  assert.equal(said('front', 77, 0), 'In front: app 77');
  assert.equal(said('supply', 1, 3920), 'External power connected, battery at 3920 mV');
  assert.equal(said('clock', 0, -90), 'Clock set back by 1 min 30 s');
  assert.equal(said('later', 5, 6), 'later 5 6');
});

test('saved as JSON and read again, the same; as CSV, names quoted', async () => {
  const d = await readUsage(on(new UsageModel()));
  assert.deepEqual(loadUsage(JSON.stringify(d)), d);
  assert.throws(() => loadUsage('{'), /not JSON/);
  assert.throws(() => loadUsage('{"a":1}'), /not a power diary/);
  assert.throws(() => loadUsage('{"format":"janus-usage","hours":[]}'), /has no apps/);
  const apps = toCsv(d, 'apps').split('\n');
  assert.equal(apps[0], 'hour,app,visits,lit_ms,light,run_ms,kcycles,gpu_us,frames,inputs,tail_ms,name');
  assert.ok(apps.some((l) => l.endsWith(',"Mail, ""new"" <b>&amp;</b>"')));
  assert.equal(apps.length, d.apps.length + 2);
  const wakes = toCsv(d, 'wakes').split('\n');
  assert.equal(wakes[0], 'hour,source,deep,idle,name');
  assert.equal(wakes[1], '0,20,60,0,wait system');
  assert.ok(wakes.some((l) => /^\d+,25,\d+,\d+,irq gpio@500a0000$/.test(l)));
  assert.equal(toCsv(diary([], { wakes: [wake(0, 99, 1)] }), 'wakes').split('\n')[1], '0,99,1,0,source 99');
  assert.ok(toCsv(d, 'hours').split('\n')[1].endsWith(',30,0.1.0-a1b2c3d'));
  assert.equal(toCsv({ ...d, events: [] }, 'events'), 'seq,name\n');
  const old = await readUsage(on(new UsageModel(undefined, OLD_USAGE)));
  assert.equal(toCsv(old, 'hours').split('\n')[0].split(',').at(-1), 'unused');
  assert.deepEqual(loadUsage(JSON.stringify(old)), old);
});

test('usage.mjs prints the page\'s report, and compares two files', async () => {
  const d = await readUsage(on(new UsageModel()));
  const old = await readUsage(on(new UsageModel(usageDays({ start: T0 - 5 * 86400 }), OLD_USAGE)), { now: new Date('2026-12-18T08:00:00Z') });
  const dir = mkdtempSync(join(tmpdir(), 'usage-'));
  const tool = new URL('../usage.mjs', import.meta.url).pathname;
  const run = (...args) => spawnSync(process.execPath, [tool, ...args], { encoding: 'utf8' });
  // Without the breaks between lines, so that a sentence can be looked for
  const flat = (s) => s.replace(/\s+/g, ' ');
  try {
    const file = join(dir, 'saved.json'), before = join(dir, 'old.json'), bad = join(dir, 'bad.json');
    writeFileSync(file, JSON.stringify(d));
    writeFileSync(before, JSON.stringify(old));
    writeFileSync(bad, 'not it');
    const raw = execFileSync(process.execPath, [tool, file], { encoding: 'utf8' });
    assert.ok(raw.split('\n').every((l) => l.length <= 110), 'a line too long');
    const text = flat(raw);
    for (const x of report(d).days) {
      const o = outline(d, x);
      assert.ok(text.includes(`${dayName(x.day)}, `), x.day);
      for (const p of [...o.parts, o.detail]) {
        for (const b of p.blocks) {
          const said = b.text ?? b.note ?? b.warn ?? b.item?.lines.join(' ') ?? b.table.rows.flat().at(-1);
          assert.ok(text.includes(flat(said)), `${p.key}: ${said}`);
        }
      }
      for (const t of o.findings) assert.ok(text.includes(t), t);
    }
    // The file has two versions
    assert.match(text, /Versions Now: 0\.1\.0-e4f5a6b, 28 h .* Before: 0\.1\.0-a1b2c3d, 34 h/);
    const one = run(file, '2026-12-20').stdout;
    assert.ok(one.includes('Sunday 20 December') && !one.includes('Saturday 19 December'));
    const none = run(file, '2020-01-01');
    assert.deepEqual([none.status, /has no 2020-01-01/.test(none.stderr)], [1, true]);

    const two = run('--compare', before, file);
    assert.equal(two.status, 0);
    assert.match(flat(two.stdout), /Now: 0\.1\.0-e4f5a6b.*Before: 0\.1\.0-a1b2c3d/);
    const chosen = run('--compare', before, file, '--before', 'an unnamed version (read 2026-12-18 08:00)', '--now', '0.1.0-a1b2c3d');
    assert.match(flat(chosen.stdout), /Before: an unnamed version \(read 2026-12-18 08:00\)/);
    assert.deepEqual([run('--compare', before, file, '--now', 'X').status, run(bad).status, run('--compare', file, bad).status], [1, 1, 1]);
    assert.deepEqual([run().status, run('--compare').status, run('--nonsense', file).status, run(file, '2026-12-20', file).status], [2, 2, 2, 2]);
  } finally {
    rmSync(dir, { recursive: true });
  }
});

/*
 * The least of a document for usage-view.js: elements that keep what is put into them. It has no
 * innerHTML on purpose: a view that used one would show nothing here
 */
class Node_ {
  constructor(document, tag) {
    Object.assign(this, { ownerDocument: document, tag, nodeType: 1, className: '', children: [], style: {}, attributes: {}, on: {} });
    this.classList = { add: (c) => { this.className += ` ${c}`; }, remove: (c) => { this.className = this.className.split(' ').filter((x) => x !== c).join(' '); } };
  }

  append(...x) { this.children.push(...x); }
  replaceChildren(...x) { this.children = x; }
  setAttribute(k, v) { this.attributes[k] = v; }
  addEventListener(k, f) { this.on[k] = f; }
  getBoundingClientRect() { return { left: 100, width: 240 }; }
  focus() { this.ownerDocument.focused = this; }
  get textContent() { return this.children.map((x) => (x.nodeType ? x.textContent : x)).join(''); }
  set textContent(t) { this.children = [t]; }
  all() { return [this, ...this.children.flatMap((x) => (x.nodeType ? x.all() : []))]; }
  with(cls) { return this.all().filter((x) => x.className.split(' ').includes(cls)); }
  querySelector(s) { const [tag, cls] = s.split('.'); return this.with(cls).find((x) => x.tag === tag) ?? null; }
}

function shown(d, day) {
  const document = { createElement: (tag) => new Node_(document, tag) };
  const root = new Node_(document, 'div');
  showUsageReport(root, d, day);
  return root;
}

test('the page: the latest day first shown, another one picked, names as text', async () => {
  const d = await readUsage(on(new UsageModel()));
  const root = shown(d);
  const text = () => root.textContent;
  assert.ok(text().includes('Monday 21 December 2026') && !text().includes('Sunday 20 December 2026'));
  const picks = root.all().filter((x) => x.tag === 'button');
  assert.deepEqual(picks.map((x) => x.textContent), ['Monday 21 December', 'Sunday 20 December', 'Saturday 19 December']);
  picks[1].onclick();
  assert.ok(text().includes('Sunday 20 December 2026'));
  assert.equal(root.ownerDocument.focused.textContent, 'Sunday 20 December');
  // Told in a text node, whole: no element of it, and nothing escaped
  const mail = root.with('named').find((x) => x.textContent.startsWith('Mail'));
  assert.equal(mail.children[0], 'Mail, "new" <b>&amp;</b>');
  assert.ok(!root.all().some((x) => x.tag === 'b'));
  // Everything a tooltip would have is in a table, folded, as the timeline is
  assert.ok(root.all().filter((x) => x.tag === 'details').every((x) => !x.open));
  // The questions in their order, a card for each
  assert.deepEqual(root.all().filter((x) => x.tag === 'h2').map((x) => x.textContent), ['Days', 'Sunday 20 December 2026', 'CPU by app', 'Screen by app', 'What woke the CPU in the dark',
    'Raises of the wrist', 'Deep sleep in the dark', 'Versions', 'How long each was at work', 'In detail']);
  assert.deepEqual(root.with('tile').map((x) => x.with('label')[0].textContent), ['Battery', 'Screen lit', 'Deep sleep', 'CPU awake']);
  assert.match(root.with('tile')[0].textContent, /^Battery85% → 98%23 h 20 min on the battery alone, a fall of 11%$/);
});

test('the page and usage.mjs say the same', async () => {
  const d = await readUsage(on(new UsageModel()));
  const x = report(d).days[1];
  const o = outline(d, x);
  const text = shown(d, x.day).textContent;
  for (const p of [...o.parts, o.detail, versionPart(report(d).versions)]) {
    for (const b of p.blocks) {
      for (const said of [b.text, b.note, b.warn, ...(b.item?.lines ?? []), ...(b.table?.rows.flat() ?? [])].filter(Boolean)) assert.ok(text.includes(said), `${p.key}: ${said}`);
    }
  }
  assert.ok(o.findings.length && o.findings.every((t) => text.includes(t)));
});

test('the hours: 24 columns inside their plot, an hour read by pointer and by keys', async () => {
  const root = shown(await readUsage(on(new UsageModel())), '2026-12-19');
  const [plot] = root.with('plot');
  const [reading] = root.with('reading');
  const columns = root.with('col');
  assert.equal(columns.length, 24);
  const heights = columns.map((c) => parseFloat(c.children.at(-1).style.height));
  assert.ok(heights.every((h) => h >= 0 && h <= 100) && heights[0] > 99, `${heights}`);
  // The low hour is told by its mark, not by its colour alone
  assert.deepEqual(columns.flatMap((c, h) => (c.with('mark').length ? [h] : [])), [13]);
  assert.ok(columns[13].className.split(' ').includes('low') && columns[13].textContent === '!');
  assert.ok(heights[21] > 99);
  assert.deepEqual(root.with('legend')[0].children.map((x) => x.textContent), ['90% or more', '!low, under 90%']);
  assert.equal(root.with('limit')[0].style.bottom, '90%');
  const first = reading.textContent;
  assert.match(first, /^The lowest, 13:00 to 14:00: in deep sleep for 81\.4% of 54 min dark, which is low\. The screen came on 16 times, battery 90%\.$/);
  plot.on.pointermove({ clientX: 100 + 10 * 21 + 5 });
  assert.match(reading.textContent, /^21:00 to 22:00: in deep sleep for 99\.5% of 59 min dark/);
  plot.on.keydown({ key: 'ArrowRight', preventDefault() {} });
  assert.match(reading.textContent, /^22:00 to 23:00: in deep sleep for 99\.5%/);
  assert.equal(root.with('at').length, 1);
  plot.on.blur();
  assert.equal(reading.textContent, first);
  assert.equal(root.with('at').length, 0);
  // No legend where all hours are of one kind
  assert.equal(shown(diary([{ dark_deep_ms: HOUR }])).with('legend').length, 0);
});

test('the versions on the page: not for one, and a choice where there are more than two', () => {
  const titles = (root) => root.all().filter((x) => x.tag === 'h2').map((x) => x.textContent);
  assert.ok(!titles(shown(diary(nights(0, 0, 3)))).includes('Versions'));
  const two = shown(both(3, 3));
  assert.ok(titles(two).includes('Versions') && !two.with('pick').length);
  const root = shown(diary([...nights(0, 0, 3), ...nights(1, 3, 3), ...nights(2, 6, 3)]));
  const [before, now] = root.with('pick');
  const names = (row) => row.children.slice(1).map((b) => [b.textContent, b.attributes['aria-pressed']]);
  assert.deepEqual([names(before), names(now)], [[['A', 'false'], ['B', 'true'], ['C', 'false']], [['A', 'false'], ['B', 'false'], ['C', 'true']]]);
  assert.match(root.textContent, /Now: C, 3 h.*Before: B, 3 h/);
  before.children[1].onclick();
  assert.match(root.textContent, /Now: C, 3 h.*Before: A, 3 h/);
  assert.equal(root.ownerDocument.focused.textContent, 'A');
  // One held against itself says so, and leaves the choice
  root.with('pick')[1].children[1].onclick();
  assert.match(root.textContent, /There is no version before A to compare it with/);
  assert.equal(root.with('pick').length, 2);
});

test('the page of a diary that is short, empty or quiet says so', () => {
  assert.match(shown(diary([])).textContent, /No hour is recorded yet/);
  const root = shown(diary([{ pct0: 80, pct1: 79, dark_deep_ms: HOUR }], { stopped: 'the watch went', gaps: [{ table: 'hours', from: 1, to: 9, why: 'overwritten' }] }));
  assert.match(root.with('warn')[0].textContent, /stopped before its end: the watch went/);
  assert.match(root.with('warn')[1].textContent, /hours 1 to 9 \(overwritten\)/);
  assert.match(root.textContent, /Nothing stands out on this day/);
  // Events before the clock was set, and no hour of them
  const early = diary([{}], { events: [{ seq: 0, utc: 12, ms: 0, kind: 'start', detail: 1, extra: 1, end: 0, tail_ms: 0 }] });
  const [before] = report(early).days;
  assert.deepEqual([before.day, outline(early, before).parts, outline(early, before).tiles], [null, [], []]);
  assert.match(shown(early).textContent, /Before the clock was set/);
});

test('the page has each element the diary\'s code asks for', () => {
  const at = (p) => readFileSync(new URL(p, import.meta.url), 'utf8');
  const html = at('../index.html'), app_ = at('../src/app.js');
  const ids = new Set([...app_.matchAll(/\$\('(usage\w+)'\)/g)].map((m) => m[1]));
  assert.ok(ids.size >= 5);
  for (const id of ids) assert.ok(html.includes(`id="${id}"`), id);
  assert.ok(html.includes('data-page="usage"'));
});

test('no file of the page speaks of currents or charge: there is nothing to know them from', () => {
  const files = ['../index.html', '../usage.mjs', ...readdirSync(new URL('../src/', import.meta.url)).map((f) => `../src/${f}`)];
  assert.ok(files.length > 10);
  for (const f of files) assert.doesNotMatch(readFileSync(new URL(f, import.meta.url), 'utf8'), /mAh| mA|capacity|coefficient|estimated use/, f);
});
