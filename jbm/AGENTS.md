# Janus Boot Manager

This is an independent Zephyr application. Keep startup, guards, operations,
session state, rendering and board integration in their respective layers.

- Use shared boot definitions. Keep region and ownership checks below the UI.
- Run storage operations in the appropriate job context. Handle interrupted sessions.
- Let a client in on the watch only: the answers to that question are never the web page's to give. Take
  a client that is trusted for the sign that JBM works, never one that is only connected.
- Preserve distinct model, battery and capability checks. Keep bench options explicit.
- Install only on a watch whose screen the build can drive ([Kconfig.watches](Kconfig.watches)). Treat
  any other as one JBM does not know, also if it knows the name.
- Keep `debug.conf` fit for a wrist: it is given out as a release's debug variant. No shell, no
  bench supply, no option for tests, and touch as in the plain build. Log a job's steps and why it
  refused at debug level, never each packet or page.

## Verification

Run `tests/jbm/` and JBM CTest on QEMU. Include invalid model,
low supply, cancellation, reset and recovery using simulated storage.
Run the [boot chain](../docs/development/testing.md#jbms-boot-chain) as well
when a change touches JBM's start, its own update or the partition tables, and
[the life of a watch](../docs/development/testing.md#the-life-of-a-watch) when one touches
them, the link, the session or the takeover: after a cut anywhere a watch that comes up is
not enough, JBM's update and the way back from it have to work too.

Review [Boot manager](../docs/architecture/boot-manager.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
