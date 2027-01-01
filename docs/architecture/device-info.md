# Device information

Status: implemented. Settings' About page shows the
device name, the JanusOS version, the model, the serial number and the
storage in use. This document defines the topics, their providers and
what a page shows when a fact is unavailable. The page itself is
described in [launcher destinations and system surfaces](system-surfaces.md).

## Sources

| Fact | Source | Provider |
| --- | --- | --- |
| Version | `JANUS_VERSION_FULL` from [janus_version.cmake](../../cmake/janus_version.cmake) | System service |
| Model | Devicetree root `model` (`"HK10 Pro Max+"`) | System service |
| Serial number | Zephyr `hwinfo_get_device_id`, already used by [Bluetooth](../../link/link_bt.c) | System service |
| Version of JBM | Its program in the flash, [boot/jbm.h](../../boot/include/boot/jbm.h) | [Confirmation](../../services/confirm/confirm.c) of the start |
| Storage | The volume mounted at `/user` | Storage service |
| Name | The stored `settings/device/name`, `CONFIG_JANUS_DEVICE_NAME` until one is set | Settings service |

Real watches separate read-only identity, which never changes while the
system runs, from measured state and from user preferences. The topics
follow that split, so each has one owner and one update rule.

## Topics

### `system/device`

Published once by the system service before the GUI starts; never changes
while the system runs.

| Field | Type | Content |
| --- | --- | --- |
| `version` | `DC_STR`, 32 | `JANUS_VERSION_FULL`, at most 28 bytes. Its [forms](../development/release.md#the-version) say whether it is a release and which variant |
| `model` | `DC_STR`, 32 | `DT_PROP(DT_ROOT, model)` |
| `serial` | `DC_STR`, 24 | Device ID in upper-case hexadecimal, at most 10 bytes |

A value that cannot be obtained is published as "—" (U+2014), which needs
no translation and fits every script. A build without `CONFIG_HWINFO`, as
QEMU's is, and a failed read give "—" for the serial number.

[`device_start()`](../../services/system/device.c) publishes it from
`services_start()`, before `main()` starts the boot thread that starts the
GUI. Zephyr generates a root property only when a binding declares it, so
the root compatible of each board has a binding that declares `model`
([dts/bindings/board](../../dts/bindings/board/)). The QEMU board's root
is `janus,mps2-an521`, named "QEMU MPS2-AN521". The serial number is the
first 10 bytes of the ID: on the watches, of the chip's 16-byte unique ID
in eFuse, read through Zephyr's `zephyr,hwinfo-nvmem`. Builds without
`CONFIG_HWINFO` have no device ID.

### `system/boot_manager`

Which JBM is beside this JanusOS. Published once per start; never changes while
the system runs, as only JBM changes JBM, and a restart follows.

| Field | Type | Content |
| --- | --- | --- |
| `version` | `DC_STR`, 32 | The version alone, as `system/device` has JanusOS's; "" where it is [not known](boot-manager.md#jbms-update-and-the-partition-tables) |

It is for whoever compares it with the newest one: the web page hears it in
[DEVICE_INFO](link-session.md#device_info), the phone in
[Hello](companion-protocol.md#deviceinfo). No page of the watch shows it.

JBM says nothing of itself to the JanusOS it starts, so the version is read
from JBM's program in the flash, some hundred KB. The way to the first picture
needs the flash for itself. So the confirmation's thread reads it after the
UI's first frame, before it waits for the trial to settle. That thread is below
the GUI, the file worker and the link, and it takes one page of 2 KB at a time
and holds no lock in between. The flash is as it was after that: nothing is
kept open or awake. The recovery view has no first frame to wait for. There,
and on a start that takes as long, it is read after 10 s.

Until then the topic has no value. That is different from "", which says that
JanusOS has looked. A [RAM image](../development/ram-image.md) publishes "" as it
starts. It does not read the tables of a flash that may be another vendor's. The
simulator has no table in a new flash file and so no JBM. On a flash that has
one, it reads the version as a watch does.

### `system/storage`

Published by the storage service. Every measurement runs on its own
thread.

| Field | Type | Content |
| --- | --- | --- |
| `state` | `DC_U8` | 0 unknown, 1 measured, 2 unavailable |
| `total_kib`, `used_kib`, `free_kib` | `DC_U32` | From `fs_statvfs("/user")`, in KiB |

The service measures after mounting or formatting `/user`, and on the
command `system/storage_refresh` (no arguments, no result). A refresh
within 5 s of the previous measurement replies at once without measuring,
so pages may request one whenever they appear. The Settings controller
sends it from `enter` and waits for no reply. `statvfs` runs only on the
storage thread. When the volume is not attached, `state` is 2 and the
sizes are 0.

The [storage service](../../services/storage/storage.c) publishes state 0
when it starts. It also measures after `services_erase_storage()`, which
mounts the volume again. A volume that did not mount, or that `statvfs`
cannot measure, is state 2 as well. A refresh replies `DC_OK` in every
case, after the measurement it caused.

The figure describes whatever is mounted at `/user`. In a
[RAM image](../development/ram-image.md) that is its volume in RAM, which is
expected.

### `settings/device`

A settings group like `settings/locale`, persisted by the settings service.

| Field | Type | Content |
| --- | --- | --- |
| `name` | `DC_STR`, 32 | Default `CONFIG_JANUS_DEVICE_NAME`, "Janus Watch" |

`settings/device_set` changes it, with the same mask and validation rules
as the other set commands; a name must be valid UTF-8, not empty and
without control characters. Phone pairing will set it later. Nothing in
Settings edits it.

The control characters are C0, U+007F and C1 (U+0080 to U+009F). Valid
UTF-8 excludes overlong forms, surrogates and code points past U+10FFFF.
A stored name that fails these rules is replaced by the default when the
settings load, as an out-of-range field of another group is.

## Display

[About](system-surfaces.md#pages) binds the strings through text templates
and formats storage with the `bytes` template filter
([text.h](../../gui/include/gui/text.h)): KiB in, one decimal place, units
`unit.kb`, `unit.mb`, `unit.gb` and the decimal separator `num.decimal`
from the language packs. "12.4 MB / 16 MB" is
`{system/storage.used_kib|bytes} / {system/storage.total_kib|bytes}`.
Every page can use the filter.

The unit is the largest of which there is at least one, 1024 KiB to the MB
and 1024 MB to the GB. KB are whole. MB and GB are rounded to one decimal,
which is left out when it is 0. Rounding comes first: 1048525 KiB, which
would round to 1024.0 MB, is "1 GB".

The sizes and a "—" are two labels in one place. A `When` on
`system/storage.state` attaches to each the style that shows it or hides
it, by its `opacity`: the sizes while the state is 1, the dash otherwise.

## Access

These topics are system state. Applications have no call that reads system
topics, and none is added. The serial number reaches only system pages and the
shell. The runtime tests check that call numbers 5 to 127, past the five
calls of [runtime/abi.h](../../runtime/abi/include/runtime/abi.h), fail as
unknown, so that a new call shows there for review.

## Native facilities considered

- **Zephyr `hwinfo`** is the board-independent device ID. Its value is
  printed, not interpreted.
- **Devicetree `model`** names the board variant at build time; a Kconfig
  string would duplicate it.
- **Zephyr `fs_statvfs`** reports littlefs block usage directly.

## Verification

- System service: `system/device` is published before the GUI starts, with
  the version and model of the build, and "—" for the serial in QEMU.
- The version of JBM: `tests/ftab` on made up flashes, `qemu_link_page_jbm`
  with a JBM that takes a watch over and then updates itself, with and without
  a first frame.
- Storage service: sizes after mount and after a write of known size, a
  refresh inside 5 s does not measure, and an unattached volume gives
  state 2.
- Settings service: default name, a valid change, and rejection of an empty
  name, a control character and invalid UTF-8.
- `bytes` filter tests: 0, 1023 KiB, exact and rounded MB and GB, rounding
  up into the next unit, and the unit and decimal separator of a package's
  `zh` pack in place of the system's.
- QEMU screenshot of About in both languages with real values.

The [service tests](../../tests/services/) cover the first three:
`test_device.c`, the usage and erase groups of `test_storage.c`, the
unattached volume of `janus.services.user_later` in `test_trial.c`, and
the device name, its persistence and a stored invalid name in
`test_settings.c`. The [runtime tests](../../tests/runtime/test_app.c)
cover access, the [text tests](../../tests/text/test_tpl.c) the filter, and
the `qemu_settings_about` CTest takes the screenshots
([testing](../development/testing.md)).
