# Zephyr module and patch series

This directory exposes the JanusOS module and records changes to pinned
upstream sources. The upstream Zephyr checkout is a separate dependency.

- Keep patches small and ordered. Record module path, checksum, rationale and upstream status.
- Update pins and patches together. Remove fixes included by a new upstream revision.
- On a divergent tree preserve local edits and compare with a clean checkout before reconciling.

## Verification

Verify clean setup and an already patched setup. Inspect the listed series
and build the affected boards and applications.

Review [Upstream patches](../docs/development/upstream-patches.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
