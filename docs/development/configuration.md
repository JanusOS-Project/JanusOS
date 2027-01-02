# Configuration

Choose the application and full board target first. Read its `prj.conf`,
board fragments, active port, overlays and Kconfig dependencies. Check the
resolved output under `zephyr/` before diagnosing a default. Devicetree
describes devices and wiring. Kconfig controls features and policy.

## Watch profiles

| Input | Effect |
| --- | --- |
| [JanusOS watch defaults](../../main/boards/hk10promax.conf) | Enables userspace, display idle, power-off and EPIC |
| [JanusOS bench fragment](../../main/boards/hk10promax-dev.conf) | Assumes a bench supply and treats the watch as charging |
| [JBM bench fragment](../../jbm/boards/hk10promax-dev.conf) | Assumes a bench supply, restarts instead of powering off and leaves the touch panel and its driver out |
| [Companion fragment](../../main/companion.conf) | JanusOS with the [link to a phone](../architecture/companion.md): pairing, bonds and the companion's service. Off on the watch by default |
| `-DJANUS_RAM_IMAGE=ON`, a CMake option | JanusOS to [run from RAM](ram-image.md) without writing the flash. It adds [`ram_image.conf`](../../main/ram_image.conf) after all other fragments, and [`ram_image.overlay`](../../main/ram_image.overlay). `CONFIG_JANUS_RAM_IMAGE` cannot be set without it |
| [Trace fragment](../../main/usage.conf) | JanusOS that keeps the [power diary](../architecture/power-usage.md). A release's trace variant, after the companion fragment |
| [Replay fragment](../../main/replay.conf) | JanusOS that takes [recorded movement](../architecture/motion-recording.md) in place of the accelerometer's, with [`replay.overlay`](../../main/replay.overlay) as `EXTRA_DTC_OVERLAY_FILE`. For tests only |
| [Record fragment](../../main/record.conf) | JanusOS that [records movement and touches](../architecture/motion-recording.md#recording) into unused blocks of the flash. It needs one of the overlays it names, and `-DJANUS_RAM_IMAGE=ON`. For tests only |
| [Pulse record fragment](../../main/pulse_record.conf) | JanusOS that [records the heart rate sensor's light](../architecture/heart-rate.md#the-recording) with the movement into RAM. With `-DJANUS_RAM_IMAGE=ON` alone. For tests only |
| [JBM debug fragment](../../jbm/debug.conf) | All log levels of JBM's own modules and the stack use of each thread. A release's debug variant |
| [Shell fragment](../../shell/shell.conf) | Adds a command line over the web page's link to a JBM or JanusOS development build. Never in a release: anyone in Bluetooth range could write to any address |

[Releases](release.md) say which of these are given out. A fragment that makes a
variant sets `CONFIG_JANUS_VARIANT` or `CONFIG_JBM_VARIANT`, which ends the version. A RAM image's
is "ram" by itself.

The test runner passes absolute paths via `-DEXTRA_CONF_FILE` after the west
build separator. For JBM it quotes the semicolon-separated pair of bench and
shell fragments. See [the exact invocations](../../tests/run.sh). Keep the
bench assumptions out of battery measurements. Check effective input driver
selection on each target.

For QEMU, [`mps2_radio.conf`](../../main/boards/mps2_radio.conf) with the overlay
beside it adds a [Bluetooth controller](testing.md#a-phone-for-qemu). Give the
companion fragment after it. The files of `EXTRA_CONF_FILE` come last, after what
the build adds for the board, so they have the last word.

## Diagnostic settings

Check `CONFIG_JANUS_GUI_PROFILE` for GUI instrumentation,
`CONFIG_BLIT_SF32LB_EPIC` for the device,
`CONFIG_JANUS_EPIC_POLICY` for draw selection and
`CONFIG_JANUS_EPIC_BENCHMARK` for hardware experiments. Check dependencies
before enabling a test hook. Report any instrumentation when comparing frame
time or memory. Keep expensive diagnostics and synthetic input opt-in.

When adding a setting, describe the units, bounds, default, prerequisites and
cost in its help. Exercise enabled and disabled builds and review the
[testing guide](testing.md).

For standby experiments see [power measurements](../architecture/power-management.md).
Enable `CONFIG_JANUS_POWER_STATS` for CPU accounting and
`CONFIG_JANUS_POWER_TRACE` for histories. Size the two rings with
`CONFIG_JANUS_POWER_SAMPLE_COUNT` and `CONFIG_JANUS_POWER_EVENT_COUNT`.
The power service still controls sampling frequency. A charger notification
can add a reading before the next scheduled one.

`CONFIG_JANUS_USAGE` keeps the [power diary](../architecture/power-usage.md),
what the watch did with its battery over days; [`main/usage.conf`](../../main/usage.conf)
turns it on with its storage. It takes about 270 KB of RAM. Size its rings with
`CONFIG_JANUS_USAGE_HOURS`, `CONFIG_JANUS_USAGE_ROWS` and
`CONFIG_JANUS_USAGE_EVENTS`, and the table of names with
`CONFIG_JANUS_USAGE_NAMES`.

`CONFIG_JANUS_MOTION_REPLAY` keeps the recording and its result in RAM: 6 bytes
for each of `CONFIG_SENSOR_ACCEL_REPLAY_SAMPLES`, 8 for each of
`CONFIG_SENSOR_ACCEL_REPLAY_SPANS` and 12 for each of
`CONFIG_JANUS_MOTION_REPLAY_ROWS`, 417 KB by default for 20 minutes of movement.

`CONFIG_JANUS_RECORD` keeps `CONFIG_JANUS_RECORD_PAGES` pages of 2 KB in RAM, 256 KB
by default: half an hour of movement in memory, and the time a finger may stay
on the glass before pages are written all the same.
