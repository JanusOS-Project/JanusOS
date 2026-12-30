# Haptics

Own motor timing and eligibility on the system work queue. Follow the
[command contract](../../docs/architecture/input.md#haptics-service).
Keep target selection, detent counting and edge detection with the input
consumer. Keep Zephyr device access in `zephyr/` and wiring in devicetree.

Exercise the real command and simulated GPIO in [the service
tests](../../tests/services/). Check every pulse width, delayed requests,
the shared interval, early stops, unavailable hardware and recovery.
Use [the data center tests](../../tests/datacenter/) for schema changes.
QEMU verifies switch timing. Confirm physical feedback on the watch.
