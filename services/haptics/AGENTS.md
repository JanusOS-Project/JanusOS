# Haptics

Own motor timing and eligibility on the system work queue. Follow the
[command contract](../../docs/architecture/input.md#haptics-service).
Keep target selection, detent counting and edge detection with the input
consumer. Keep Zephyr device access in `zephyr/` and wiring in devicetree.
Whether the motor may run is `settings/haptics`, which the settings service keeps:
store nothing here.

- Keep the time of a [score](../../docs/architecture/breathing.md#the-rhythm) in `score.c`, which
  knows no clock, motor or kernel: given the score, the number of the next pulse and the time now,
  it says which pulse is next and in how many ms. Work each pulse out from the start of the score,
  never from the one before.
- Schedule `s_beat` exactly while a score plays and its pulses may be felt, and `s_stop` exactly
  while a pulse runs or its start is remembered. Each run wakes a sleeping watch.
- Ask `allowed()` for every start, with whose it is. The dark silences `haptics/play` and no score.
- Hold no power lock here. The driver holds its devicetree constraint while the motor runs.

Exercise the real command and simulated GPIO in [the service
tests](../../tests/services/). Check every pulse width, delayed requests,
the shared interval, early stops, unavailable hardware and recovery. For a
score keep the table of `score_next()` in `test_score.c`, and check in
`test_haptics.c` that one is replaced, ended, silenced and on again in time,
that late pulses are left out, and how often the service wakes.
Use [the data center tests](../../tests/datacenter/) for schema changes.
QEMU verifies switch timing. Confirm physical feedback on the watch.
