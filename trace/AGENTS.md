# Runtime measurements

Use the trace interface to observe the pipeline without changing navigation
or rendering decisions.

- Document units, clock origin and scope for each stage. Durations are inclusive.
- Avoid adding overlapping or nested durations. Distinguish submission from completion.
- Bound hot-path work and keep diagnostic output outside time-critical callbacks.
- Give a new stage its name, its row in
  [Performance budgets](../docs/architecture/performance.md) and, in `trace/ui.h`,
  what its duration spans and what its value counts.

## Verification

Compare instrumentation enabled and disabled. Check event pairing on
interruption, counter rollover and overhead in the measured scene.

Review [Debugging](../docs/development/debugging.md) and the
[repository instructions](../AGENTS.md) when changing this contract.

## Power recorder

Keep the CPU idle hook bounded and free of I/O. Forward Zephyr's load hooks
when the recorder replaces the default idle callbacks. Observe samples without
resetting the governor's counter. Copy one history entry at a
time under interrupt protection and format it after unlocking. Keep raw
measurements separate from estimates and retain validity bits when exporting
readings. Check both individual options and their combination with
[the recorder tests](../tests/power_monitor/). Compare a disabled build with
the same uninstrumented image and review [power measurements](../docs/architecture/power-management.md).

A command of a layer above comes in through `trace_command_add()`. This layer
does not name it.

## Power diary

Feed it from the recorder's hooks where there is one, else with one call where
the owner's state changed. Name a cause only where the caller knows it; what
is not known is counted as unknown, and the thread that runs after a wake is
not its cause. Keep `usage_idle()` to a few additions: it runs on every wake of
the CPU. Hold interrupts locked for one row or event at a time,
and add up what is long, such as the rows of an hour, in the part nobody
writes any more. A new column goes at the end of `enum usage_col` with a new
record format. Run [the diary's tests](../tests/usage/) and, in a QEMU build
with `CONFIG_JANUS_USAGE`, the CTest `qemu_usage`. Review
[its design](../docs/architecture/power-usage.md).

## Movement recorder

A hook of `trace/record.h` is one call where the thing happens, and empty without
the option. Telling never waits, allocates, logs or wakes a thread but for a
full page. Lock interrupts for one record at a time. A change to a page or a
record that the [reader](../tools/webota/src/motion-record.js) would take for something
else needs a new `RECORD_VERSION`.
