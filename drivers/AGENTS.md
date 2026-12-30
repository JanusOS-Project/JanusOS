# Device drivers

Start with the pinned Zephyr subsystem and device model. Keep platform
policy, application state and LVGL out of drivers.

- Reuse an upstream driver or patch its missing behavior before adding a new driver.
- Use an existing API where possible. Document semantics that need a new device class.
- Keep instance data local. Obtain clocks, resets, pins and IRQs through their owners.
- Prefer register definitions over vendor runtime calls. Document and isolate exceptions.
- Specify buffer ownership, timeout recovery and behavior across power transitions.

The OPI memory driver shares timing limits between initial setup and the
SRAM clock handoff. Keep every instruction, literal and table needed while
external memory is unavailable in the retained region. A new bus master
must exclude clock changes and sleep until its last transfer completes.

## Verification

Check enabled and disabled nodes. Exercise completion, timeout, retry and
cache boundaries. State which observations require physical hardware.

Review [Driver ownership and HAL exceptions](../docs/architecture/drivers.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
