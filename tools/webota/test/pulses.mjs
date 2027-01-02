// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Made-up seconds of light and movement for the tests of their recorder, as pulse-record.js has
 * them. There is no recording of a person in the source tree.
 */
import { READINGS, SAMPLES } from '../src/pulse-record.js';

// The readings that the sensor gives up in each second (drivers/sensor/bd1688.c)
const DARK = 6, LAMP = 18;

export function* random(seed = 7) {
  for (let x = seed; ;) {
    x = (x * 1103515245 + 12345) % 2147483648;
    yield x / 2147483648;
  }
}

const wave = (ms, perMinute) => Math.sin(2 * Math.PI * ms * perMinute / 60000);

/*
 * An arm at rest, then one that walks: so many seconds of each at 72 and at 95 beats a minute. Those
 * of gaps, by their numbers, are not there, and those of bare are of a watch on a table.
 */
export function pulses({ rest = 20, walk = 20, gaps = [], bare = [], seed } = {}) {
  const noise = random(seed);
  const unrest = (most) => Math.round((noise.next().value - 0.5) * 2 * most);
  return Array.from({ length: rest + walk }, (_, n) => {
    const ms = n * 1000, walks = n >= rest, skin = !bare.includes(n);
    const light = Array.from({ length: READINGS }, (_, i) => {
      if (i === DARK || i === LAMP) return null;
      const t = ms + i * 40;
      if (!skin) return 380 + unrest(10);
      return Math.round(24000 * (1 - 0.01 * wave(t, walks ? 95 : 72) + (walks ? 0.02 * wave(t, 110) : 0))) + unrest(20);
    });
    const motion = Array.from({ length: SAMPLES }, (_, i) => {
      const t = ms + i * 20, swing = walks ? 300 : 0;
      return [1000 + Math.round(swing * wave(t, 110)) + unrest(8), 60 + Math.round(swing * wave(t, 55)) + unrest(8), 40 + unrest(8)];
    });
    return { ms, skin, held: 0, dark: 90 + unrest(5), lamp: (skin ? 5090 : 160) + unrest(5), light, motion };
  }).filter((_, n) => !gaps.includes(n));
}
