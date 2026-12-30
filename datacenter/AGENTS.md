# Topic contracts

Own topic schemas, delivery and executor dispatch. Keep the core independent
of producers, application lifetimes and LVGL.

- Choose state, event, query or command by delivery guarantees.
- Declare payload sizes and fields together. Register system topics once.
- Preserve subscriber context, bounded queues and cleanup during callback removal.
- Keep system state out of applications' reach: no runtime call reads a
  topic. See [device information](../docs/architecture/device-info.md#access).

## Verification

Run `tests/datacenter/`. Cover overflow, re-entry, timeout, unsubscription
and delivery on the expected executor.

Review [Data center](../docs/architecture/datacenter.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
