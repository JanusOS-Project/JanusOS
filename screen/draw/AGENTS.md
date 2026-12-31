# Accelerated drawing

The GUI thread owns each draw unit and its current task.

- Keep LVGL types in `adapter.c`. Convert a supported task to a plain blit job.
- Make selection deterministic and side-effect free. Use measured end-to-end
  timings including cache and staging costs. Check fidelity before speed.
- Use `transfer.c` for device ownership and private bands. Keep source,
  destination and any background valid until the matching collection.
- Lend the private bands' memory out only with no transfer in flight (`epic_bands_open()`), and
  only for a buffer that shares no cache line with other data.
- Darken a composed band over the canvas' own color (`blit_job.plain`), never over the output: it is
  written once, and may be written again.
- Reserve whole cache lines for direct writes. Retry only uncommitted rows.
  Unsupported tasks must still be drawable in software.

Run `tests/graphics` on QEMU, then compare all three policies with
`CONFIG_JANUS_EPIC_DRAW_TEST` on the target. Include clips, odd sizes,
both fault paths and an image with interpolation disabled. Check the
[graphics pipeline](../../docs/architecture/graphics.md) and
[test procedure](../../docs/development/testing.md#graphics-accelerator)
after changing the contract.
