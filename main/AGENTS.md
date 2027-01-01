# JanusOS application entry

Wire the operating system together here. Keep reusable policy in its owning
subsystem and board-specific integration in board inputs or ports.

- Initialize topics before publishers and prerequisites before starting the GUI.
- Compose the catalog once, `apps_builtin` then `wm_system_surfaces()`, before the topic table,
  and the root's strip from it. Name no application here.
- Keep recovery reasons distinct. Report UI readiness only after a successful frame.
- Never let a RAM image (`ram_image.*`, `JANUS_RAM_IMAGE`) write the flash or need anything of it. What
  sets it apart from the firmware is there and in what its symbol selects, not spread over the tree.
- Keep threads, work queues, mutexes and the flash out of `ram_lease.c`: it is there for when they hang.
- Keep diagnostic targets opt-in. Check image placement after adding static buffers.

## Verification

Build QEMU and the affected watch targets. Run startup, missing
resource and trial confirmation cases, and the [RAM image's](../docs/development/testing.md#the-ram-image). Inspect the generated memory map.

Review [Startup](../docs/architecture/startup.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
