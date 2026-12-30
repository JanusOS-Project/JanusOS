# Kernel primitives

Provide kernel primitives and their Zephyr backend. Keep application
isolation in runtime and device policy in services or drivers.

- Document allowed contexts, timeout units, ownership and error semantics.
- Keep backend-only types private. Avoid exporting Zephyr headers through public APIs.
- Preserve watchdog accounting and safe cleanup when a blocked thread exits.

## Verification

Run `tests/osal/` on QEMU. Check timeout, wake ordering,
resource exhaustion and repeated creation and cleanup.

Review [Execution contexts](../docs/architecture/threading.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
