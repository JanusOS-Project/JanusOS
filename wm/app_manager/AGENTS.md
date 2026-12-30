# Application manager

AM owns runtime handles, admission and foreground state. Enumeration and
reservation must remain possible without starting application threads.

- Maintain a single foreground and enforce background and resident limits.
- Never block on the reaper. Keep reclaiming rows unavailable until collection.
- Hold with `am_hold()` a destination that is in front and must not run. It counts as the
  foreground and has not ended, and only `am_activate()` lets it run.
- Handle an unexpected foreground exit explicitly and release abandoned reservations.
- Give a system surface a row without a handle: ready at once, one `enter` per activation
  and one `leave` when the foreground moves away. Never trim, reclaim or collect it.

## Verification

Exercise first start, suspension, background rotation, admission under pressure,
failed start and restart. Check resident and reclaiming counts after collection.
For a system surface, check refused and repeated activation and the `system` count.

Review [Application lifetime](../../docs/architecture/applications.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
