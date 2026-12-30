# Port a board

Compare the [watch definition](../../boards/hk/hk10promax/) with the
[QEMU board extension](../../boards/janus/). Decide whether a new qualifier,
board or upstream SoC change is needed before copying files.

1. Select the supported SoC and toolchain. Put the model, qualifiers, board
   metadata, Kconfig defaults, pinctrl and device tree in the board directory.
   Start from enabled upstream devices and add only missing bindings. Give the
   root node a compatible whose [binding](../../dts/bindings/board/) declares
   `model`; `system/device` publishes it, and without one it is "—". The
   serial number is the `hwinfo` device ID, "—" without `CONFIG_HWINFO` and
   a driver that provides it.
2. Describe RAM, boot reservations and storage layout independently from
   display and input wiring. Check that reserved regions agree across both
   applications and linker scripts.
3. Set chosen devices and connect each through its subsystem. Add a
   [driver](adding-a-driver.md) only where existing support cannot represent
   the hardware.
4. Use [the default port](../../ports/port_default.c) where possible. Put
   simulator bridges and board-specific firmware behavior under `ports/`.
   Keep application code independent of the selected board.
5. Review [board selection](../../cmake/janus_app_board.cmake) and each
   application's configuration, image packaging and tests. Add the target
   to the relevant build matrix with a distinct output directory.

Inspect the merged device tree, memory map, selected model and image sizes.
Validate boot handoff, time, input, display, storage and power individually.
Use simulated storage for recovery tests. Document hardware observations,
remaining assumptions and known unsupported devices in the hardware guide.
