# Graphics acceleration

The driver owns hardware jobs, cache visibility and completion. The LVGL
draw adapter owns task selection. Keep those contracts separate.

- Use the Zephyr blit device API and the chosen controller from devicetree.
- Keep vendor register definitions private. Do not link the EPIC or EZIP runtime.
- Store state per instance. Publish timing before releasing the submitting thread's job.
- Validate format, stride, clip, alignment and transform before writing destination pixels.
- Bound completion waits and quiesce failed transfers before handing buffers back.
- Hold the device busy from the first cache operation through invalidation.
  Balance each runtime reference, including failed submissions. Keep
  zero-coverage jobs clockless. Test the hardware clock and PM state
  after a dropped interrupt and while a second client holds the device.

## Verification

Run `tests/graphics` on QEMU for geometry and sampling. Retest negative
angles, independent scales, clipped origins and overflow after changing
transform arithmetic. Verify the watch image has no vendor engine symbols.
Compare against software with the cases in `tests/support/epic_matrix.c`.
Measure cold and repeated submissions on hardware and check recovery after failure.

Retain separate engine and LVGL logs. Validate both with
`tests/scripts/epic_report.py` following the
[device comparison procedure](../../docs/development/testing.md#graphics-accelerator).
Preserve raw pixel differences for operations outside automatic dispatch.

Review [EPIC integration](../../docs/architecture/drivers.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
