# Display and pointer integration

Adapt LVGL to the selected display and input devices. The panel driver owns
controller commands. The port owns display idle policy.

- Keep transfer buffers alive until the device releases them. Signal each flush once.
- Draw into the same buffer whether a display starts or not (`screen_start()`): a speed measured on
  a board without one is to say something of a watch.
- Preserve partial updates, correct stride and first-frame visibility after blanking.
- Pass coherent touch samples to the GUI owner and preserve release events.
- Keep LVGL draw adapters and their dispatch policy in [draw](draw/AGENTS.md).
  Use the selected blitter through the device API. Do not issue register
  operations or wait on the physical display from a draw callback.

## Verification

Exercise full and partial redraws, bursts of touch input and blank then wake.
Measure physical transfer completion separately from LVGL drawing.

Review [Graphics pipeline](../docs/architecture/graphics.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
