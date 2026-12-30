# Dependency pins

The west manifest selects the upstream revisions and imported modules that
make a checkout reproducible.

- Keep pins explicit. Review the module allowlist and transitive changes on upgrades.
- Import LVGL at the Zephyr manifest revision. Verify both the optional
  library-only mode and Zephyr's standard display example on QEMU.
- Fetch Expat independently from the renderer. Check the syntax reader
  against the supported XML subset and run the package and preload tests.
- Fetch the step counter's project by pinned revision. Compile only that
  algorithm and verify that replay preserves step events.
- Reconcile every affected patch and controller blob with a new revision.

## Verification

Repeat setup in a clean checkout, inspect the resolved module paths and
run both applications and the affected test matrix.

Review [Upstream patches](../docs/development/upstream-patches.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
