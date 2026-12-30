# Retained diagnostics

JanusOS and JBM share a retained log and crash area across resets.
Coordinate region changes with both images.

- Keep fault handling bounded and independent of normal worker progress.
- Validate retained lengths and state before consuming bytes after reset.
- Keep the last `LOGRAM_LEFT` bytes out of the crash record and of every reader: a program leaves
  a key there for the next one. Do not log or dump them.
- Keep simulator persistence, disabled stubs and the on-device layout consistent.

## Verification

Check an empty area, wraparound, a simulated reset and damaged state. Verify
that disabling `CONFIG_JANUS_LOGRAM` keeps both firmware builds linkable.

Review [Memory](../docs/architecture/memory.md) and the
[repository instructions](../AGENTS.md) when changing this contract.

Run `tests/logram` after a change to the layout: it restarts QEMU on a retained
region. Its frame tests are for changes to Cortex-M crash capture. Exercise missing
context, handler mode and stack bounds before using a retained record to diagnose a
watch reset.
