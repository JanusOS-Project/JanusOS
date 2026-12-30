# Application execution

Own app threads, domains, syscall dispatch and reclamation. Keep foreground
selection and page ownership in WM.

- Keep isolation details in `isolation/`. Preserve existing call numbers and payload layouts.
- Validate sizes, user memory and topic ownership before accessing application data.
- Separate termination from reclamation. Keep handles valid until their final consumer exits.

## Verification

Run `tests/runtime/` and `tests/isolation/` with the required protection
settings. Check invalid arguments, thread failure and a clean second launch.

Review [Runtime and isolation](../docs/architecture/runtime.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
