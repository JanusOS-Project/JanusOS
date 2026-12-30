# Build helpers

These functions define layer visibility, board selection, image generation
and shared build rules for application and test targets.

- Keep public usage requirements narrow. Add implementation dependencies privately.
- Declare generated outputs and dependencies so incremental changes rebuild correctly.
- Keep LVGL source selection in Zephyr. Expose only the renderer headers
  to portable layers and test the allocation, assertion and blend hooks.
- Keep target and host compilation separate. Check both sides of a generator change.

## Verification

Configure fresh directories, rebuild incrementally after changing an input,
and verify affected configurations including JBM layer checks.

Review [Build system](../docs/development/build-system.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
