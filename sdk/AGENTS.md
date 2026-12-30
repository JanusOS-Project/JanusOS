# Application SDK

The SDK executes on application threads and sees the public runtime ABI.
Its library has no application domain of its own.

- Keep the library free of mutable globals. Preserve the `no_globals.cmake` build check.
- Use caller-owned storage and explicit lengths. Document event payload lifetime.
- Keep runtime internals, kernel handles and LVGL out of headers and return values.

## Verification

Run `tests/sdk/` and an application round trip. Check invalid sizes, missing
handlers, event dispatch and isolation between instances.

Review [Runtime](../docs/architecture/runtime.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
