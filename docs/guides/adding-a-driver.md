# Add a driver

Read [driver ownership](../architecture/drivers.md) first. Search the
pinned Zephyr source for the compatible, subsystem API and similar devices.
Use an [upstream patch](../development/upstream-patches.md) when the shared
driver needs a correction.

## For a device missing from Zephyr

1. Describe the compatible and required properties under
   [dts/bindings](../../dts/bindings/). Include the existing bus or device
   class schema where appropriate. Put actual pins, addresses, clock providers
   and interrupts in the board description.
2. Add the implementation to the appropriate driver directory. Wire its
   Kconfig and CMake selection to the subsystem and enabled nodes. Check
   that disabling the node removes the dependency.
3. Separate immutable configuration from per-instance runtime data. Use
   `DEVICE_DT_INST_DEFINE` and the subsystem's `DEVICE_API` where applicable.
   Inspect [the MSPI controller](../../drivers/mspi/mspi_sf32lb_lcdc.c)
   for an instance definition, interrupt wiring and clock acquisition.
4. Check dependencies before use. Set up pins, clocks, resets and interrupts
   through their owners. Define who may submit work, when buffers can be
   reused and how timeouts clear hardware state.
5. Explain any missing subsystem semantics. For unavoidable vendor calls,
   record the exact operations and why native support cannot yet cover them.
   Keep vendor handles private. Review the impact on suspend and resume.

## Verify

Check the generated node and resolved driver symbols. Compile with the device
enabled and disabled. Simulate bad input, missing dependencies and timeouts.
On hardware measure the bus rate, observe interrupt completion and repeat the
operation after a failure. For DMA verify cache boundaries, partial transfers
and data integrity. Include a second instance test if supported.
