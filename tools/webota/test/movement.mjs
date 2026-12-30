// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Made-up movement for the tests of a replay: what an arm does, as "ms,x,y,z". There is no
 * recording of a person in the source tree.
 */
const RATE = 50;
// What the sensor reads at rest: the arm down by the side, and the dial tilted toward the eyes
const DOWN = [1000, 60, 40];
const VIEW = [40, -640, 767];
const LYING = [0, 0, 1000];

// Always the same small unrest, as of an arm that is not on a table
function* unrest(seed = 7) {
  for (let x = seed; ;) {
    x = (x * 1103515245 + 12345) % 2147483648;
    yield (x / 2147483648 - 0.5) * 24;
  }
}

export function movement() {
  const lines = ['ms,x,y,z'];
  const noise = unrest();
  let at = 0;
  const put = (v, shake = true) => {
    lines.push([at++ * 1000 / RATE, ...v.map((c) => Math.round(c + (shake ? noise.next().value : 0)))].join(','));
  };
  const hold = (pose, s, shake) => { for (let i = 0; i < s * RATE; i++) put(pose, shake); };
  // From one pose to another, easing in and out as an arm does, with gravity's length kept
  const turn = (a, b, s) => {
    for (let i = 0; i < s * RATE; i++) {
      const part = (1 - Math.cos(Math.PI * i / (s * RATE))) / 2;
      const v = a.map((c, k) => c + (b[k] - c) * part);
      put(v.map((c) => c * 1000 / Math.hypot(...v)));
    }
  };
  // Steps at 1.9 a second, each landing pulling twice along the arm, which swings once in two
  const walk = (s) => {
    for (let i = 0; i < s * RATE; i++) {
      const p = 2 * Math.PI * 1.9 * i / RATE;
      put([DOWN[0] + 260 * Math.sin(p) + 90 * Math.sin(2 * p), DOWN[1] + 180 * Math.sin(p / 2), DOWN[2] + 120 * Math.cos(p / 2)]);
    }
  };
  const look = (s) => { turn(DOWN, VIEW, 0.6); hold(VIEW, s); turn(VIEW, DOWN, 0.6); };

  // On a table until the watch parks, put on, a walk, looks at the watch, still again
  hold(LYING, 8, false);
  turn(LYING, DOWN, 1);
  walk(25);
  hold(DOWN, 2);
  look(3);
  hold(DOWN, 4);
  look(4);
  hold(DOWN, 3);
  hold(DOWN, 9, false);
  // A time without samples, as while parked; woken by an arm that moves already
  at += 40 * RATE + 7;
  walk(12);
  hold(DOWN, 2);
  look(2);
  hold(DOWN, 6, false);
  return lines.join('\n') + '\n';
}
