# SF32LB52x integration

Use the pinned Zephyr SoC support, the selected HAL module and the
[patch manifest](../../zephyr/patches.yml) to reproduce the platform.
The [HK10 board](hk10promax.md) supplies the wiring. Firmware-specific
overlays choose resources for each program.

## Trace a hardware failure

1. Start at `zephyr/zephyr.dts` and `zephyr/.config`. Find the active node,
   clock provider, reset, interrupt number, pin group and driver selection.
2. Check initialization order. Code running before ordinary driver setup
   cannot assume the normal device is ready. Keep any early access narrowly
   scoped and hand ownership over explicitly.
3. Compare `zephyr/zephyr.map` with the [memory layout](../architecture/memory.md).
   The watch executes from PSRAM. Inspect code, stacks, vectors, callbacks
   and buffers before changing a memory clock or supply.
4. For transfers involving the CPU and a peripheral, identify who last wrote
   each buffer, the cache-line boundaries and the event returning ownership.
   Test unaligned clips and adjacent data. The JanusOS overlay reserves an
   on-chip EPIC scratch region.
5. On reset, distinguish retained SRAM, boot state and persistent records.
   Trace the source of a wake before changing key handling.

## Changes shared by boards

A correction in the upstream clock, SoC initialization or power-off path
belongs in the [patch series](../development/upstream-patches.md). Keep
board pin assignments and regulator wiring in devicetree. Use the
[driver decision table](../architecture/drivers.md) for missing peripherals.
Check both firmware images since their memory use and startup order differ.
