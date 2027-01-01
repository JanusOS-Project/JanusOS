# Regression tests

Use Twister for API contracts, CTest for application integration and scripts
for observable UI sequences. Keep fixtures isolated and repeatable.

- Declare target requirements and explicit skip conditions. Keep both QEMU Twister runs and compare output.
- Assert outcomes and cleanup. Include the smallest input sequence that reproduces a failure.
- The firmware as it is given out has the plain name and options: a script for what a user has
  runs on it. What only an application shows runs on the applications of `apps/`, built in with
  `JANUS_TEST_APPS`. An option for tests has TEST in its name, which a release refuses.
- Scripts and checks are for a screen of any size. Work out a place that goes by its right or
  bottom edge or by its middle from the size, `{w-64}` in a script and `screen_w` in a check
  ([how](../docs/development/testing.md#script-time)).
- When comparing CPU policies, enter through the device input queue and
  release every held input. Check the log session and record scan intervals
  separately from first display latency. See the [test matrix](../docs/development/testing.md).
- Keep stage totals in the same input windows as cadence. Preserve the
  optional detailed report and reject incomplete or repeated stage groups.
- Match graphics captures by operation, pitch, clock and policy. Keep the
  software control. Check direct device accuracy separately from automatic
  LVGL dispatch, including rejected work and recovery.
- Include old and incompatible page versions in negative fixtures only.
  Test owner release separately from view deletion.
- Start a time checked to the millisecond with `test_next_tick()` (`common/tick.h`).
- Guard speed by counting work on QEMU (files read, catalogs parsed, objects built) and by
  limits on time on the watch. A time measured on QEMU is not evidence.
- Keep device-only instrumentation behind test settings. Document what a simulator cannot measure.

## Verification

Run the cases of what is new or was changed and inspect the actual test count. Run
`tests/run.sh` once, after everything planned is done, and report skipped cases and
baseline failures. After a fix rerun only what failed
([when to run what](../AGENTS.md#verify-and-submit)).

Review [Testing](../docs/development/testing.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
