# Debugging

Start with one input sequence, one matching build and one observable result.
Record the target and effective configuration. Preserve the first failing
output before changing several settings.

## Reproduce a UI issue

Build [JanusOS for QEMU](getting-started.md#emulated-cortex-m33) and run
the screenshot and smoke tests with their fixtures.

```sh
ctest --test-dir build/qemu -V -R '^qemu_(hello|smoke)$'
```

Compare `build/qemu/qemu_hello.png` with the object tree and window state
from [the smoke script](../../tests/scripts/smoke.bridge). To reproduce a
gesture, copy [a bridge script](../../tests/scripts/edge_back.bridge) and
run it against its own flash file.

```sh
cd build/qemu
cp ../../tests/scripts/edge_back.bridge replay.bridge
bridge/janus_bridge --script replay.bridge --flash replay.bin zephyr/zephyr.elf
```

Use `x` for console commands, `p`, `m` and `r` for touch input, and
`until MS TEXT` for a bounded wait on a console line. Use `wait MS` for
the timing of a gesture. Use `shot FILE.png` to save the current frame and
continue the script. The times are the board's, counted in instructions as
in Twister, so a replay does the same in every run
([script time](testing.md#script-time)). To capture a frame
inside an animation, hold the GUI clock with `x clock hold` and advance it
with `x clock step`, see [Testing](testing.md).

## Narrow the fault

| Symptom | Evidence |
| --- | --- |
| Page missing | The log's `cannot open page` with its reason, catalog entry, packaged path, override revision, loader error |
| Input accepted twice | Physical event, phase count, wake consumption and active layer |
| Slow first open | Staging, glyph reads, page construction, capture and draw timing |
| Stale rectangle | Invalidation, clip, buffer ownership and display completion |
| Boot loop | Boot record, attempted slot, reset cause, confirmation and retained log |
| Incorrect battery state | Effective supply configuration, gauge sample and charger status |

Use QEMU to reproduce Arm behavior with [bridge scripts](../../ports/mps2/).
For a hardware-only symptom compare the same scene with acceleration enabled
and disabled. Inspect cache maintenance, interrupt completion and panel timing.
Keep instrumentation overhead visible in the report. See
[Graphics](../architecture/graphics.md) and [Power](../architecture/power-management.md).

A Twister run can take much longer on the host while it prints the same
emulated times. Count the guest's instructions with a QEMU TCG plugin before
looking for a busy loop. If the count is unchanged, profile QEMU itself. The
QEMU board keeps code out of `0x1000E000`-`0x1000EFFF`
([scs_gap.ld](../../boards/janus/mps2/scs_gap.ld)). Code there shares QEMU's
TLB slots with the System Control Space. Zephyr's MPU code there made QEMU
clear a 16 MiB TLB at every context switch.
