# Shared boot contracts

The loader and running system share selection, placement, record and handoff
formats. Keep selection decisions independent of recovery UI.

- Preserve wire layout, byte order, sequence semantics and unknown record handling.
- Distinguish a confirmed slot, trial attempt, RAM start and missing state.
- Account for the shared system image when evaluating fallback candidates.

## Verification

Run `tests/boot/` and `tests/ftab/`. Cover torn pages, rollover, retries,
invalid image bounds and an interrupted transfer between programs.

Review [Boot selection](../docs/architecture/boot-manager.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
