# Storage and persistence

Use the [board layout](../../boards/hk/hk10promax/hk10promax-layout.dtsi)
and the generated `zephyr/zephyr.dts` for offsets and sizes. Geometry and
reserved areas matter even when two builds expose the same logical paths.

| Region | Purpose | Consequence of a change |
| --- | --- | --- |
| Flash tables and vendor areas | Early boot and device data | Changes can affect recovery before JBM runs |
| `jbm-a` and `jbm-b` | Boot manager images | Affects the program responsible for recovery |
| `code-a` and `code-b` | JanusOS images | Selection depends on the boot record and current system image |
| `boot-record` | Installation and confirmation history | Must remain readable after a torn write or rollover |
| `sys` | Shared base resources | A replacement can invalidate a previous slot's resource pairing |
| `user` | Writable settings, and [resources](resources.md) in a build that reads them there | Formatting loses user content |
| `log` and `crash` | Persistent diagnostics | Distinguish these from retained [log RAM](../../logram/) |

## Boot record

[Records](../../boot/include/boot/record.h) are appended one NAND page at a
time. A scan ignores unreadable or incomplete records and applies valid ones
in sequence order. Rollover copies the latest state to the other erase block
before publishing its block marker. An interrupted copy must leave a usable
previous block. Preserve the distinction between image and record sequence
numbers when adding a record type.

## First use

First confirmation on an installed watch can clear crash and log storage and
format the user volume. `USER_READY` records completion. Interruption before
that marker can cause initialization to repeat. Treat this as a destructive
boundary in a recovery review. Ordinary resource lookup uses the
[merged resource tree](resources.md). It cannot establish that an update or
a first boot is safe for existing data.

This happens some seconds after the watch face is up. The new volume has no
resources, so what the GUI has loaded by then stays good, and the pages, settings
and languages can be used at once, without a restart.

Use simulated storage to test unreadable pages, interrupted writes, rollover
and repeated initialization. Start with [boot tests](../../tests/boot/) and
[NAND tests](../../tests/nand/).

A [RAM image](../development/ram-image.md) does none of this. Its `/user` is in RAM, it
confirms nothing, and `protected-blocks = <0 0>` has the driver refuse every change of the chip.

## Flash chips the driver does not know

The driver finds the chip in hal_sifli's table by its ID. A chip that is not in
the table is only read, on one data line, and has the size its ONFI parameter
page gives. No flash device opens over it. Winbond's W25M, two chips under one
ID, is not used at all.

One block of such a chip can be unlocked for a change. The
[early operations](../../drivers/include/janus/drivers/nand_early.h), which work
before any driver has started, have the same rule. They drive the chip only if
its blocks have the board's size and its parameter page left no doubt. The
protected blocks of the devicetree hold in both. A chip of the table is driven
as it always was and never asked for the page.

The [fake MPI2](../../tests/nand_mpi/) runs both sources of the watch over a chip
that misbehaves on purpose. It also compares each register access a known chip
sees with those recorded before unknown chips were driven. If that test fails,
try the change on a watch before you record the new values. The simulated NAND
can play an unknown chip for a whole program
([simnand.py](../../tools/simnand.py), `chip`). To try the real driver on a watch
whose chip is known, build with
`CONFIG_JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN=y`. Such a build is never given out.

## A chip without a table of bad blocks

hal_sifli's sifli_bbm keeps the table in the last 1/32 of the chip, twice, and the
watch's own boot loader reads the same one. On a chip that lacks either copy it
erases that whole part and makes the table anew. JanusOS and the simulators let it.
JBM on a watch does not (`CONFIG_FLASH_NAND_BBM_MAKE_TABLE`), as nothing may be
changed before there could be a backup. It looks for both copies first, in the
same blocks as sifli_bbm. If one is missing it opens no flash device, and the
flash is only read, as one with an unknown chip.

`simnand.py` makes a chip with a table (`table`) and one without (`new`). A flash
file that the simulator makes itself has one, as the bridge puts it there.

## Settings of Zephyr's own subsystems

The values of the services and what Zephyr's subsystems keep share one settings
file, `CONFIG_SETTINGS_FILE_PATH`. Ours are under `janus/`,
Bluetooth's bonds under `bt/`. Zephyr's subsystems save on whatever thread they are,
which would break the rule that only the storage thread touches the flash. With
`CONFIG_JANUS_STORAGE_SETTINGS` the storage registers a store of its own as the
destination of saves. It copies the value into the table of posted ones and returns.
The storage thread writes it to the file, through a second handle of the
file's store, with nothing of the settings subsystem locked.

| | A service's value | A value of Zephyr's subsystems |
| --- | --- | --- |
| Written | `CONFIG_JANUS_STORAGE_SAVE_DELAY_MS` after the last save | At once. They are rare, and a bond must not be lost to a restart |
| Too long, or no room | `STO_EINVAL`, `STO_EFULL` | An error from `settings_save_one()`, and a line in the log |
| Loaded | `sto_kv_load()` | `sto_settings_restore()`, which calls the subsystem's own handler on the storage thread |
| `/user` left alone or broken | Waits, or is tried again | The same |

A value is limited to `CONFIG_JANUS_STORAGE_VALUE_MAX` and a name to
`CONFIG_JANUS_STORAGE_KEY_MAX` less one. A bond fits both.

The settings subsystem has to start even when `/user` cannot be mounted, or Bluetooth
does not come up. Two [patches](../../zephyr/patches.yml) belong to this: the file
backend starts before its file system, and Bluetooth's settings no longer make the
code writable for the CPU, which is of no use to a file.

## Space in use

The storage service measures the volume at `/user` with `fs_statvfs()` on
its own thread and publishes `system/storage` in KiB: after mounting or
formatting it, after an erase, and on `system/storage_refresh`, at most
once in 5 s. Nothing else measures the volume. See
[device information](device-info.md#systemstorage).

## Logs

`CONFIG_JANUS_STORAGE_LOG` adds [logs](../../services/storage/storage.h) for
data that grows, which a setting must not: `sto_log_append()` adds a block of
up to 4 KB and `sto_log_read()` gives the blocks back in order. Both return at
once. The work is done on the storage thread, which then calls the caller
back. Until then the buffer is the storage's. A block is read back whole or
not at all.

| Log | What it has | Written |
| --- | --- | --- |
| `usage` | The [power diary](power-usage.md) | At each full hour and before a restart |
| `health` | The [steps of the last days](services.md#activity-history) | At most every 2 hours, and before a restart |

A log is two files, `/user/<name>/0.log` and `1.log`, each with a size limit.
When the one in use is full the other one is emptied and used, so the last
full file always stays. Numbers in the files are little endian:

| Part | Layout |
| --- | --- |
| Header, 16 bytes | `JLOG`, u16 format, u16 0, u32 number, u32 CRC-32 of the 12 bytes before it |
| Block | u32 length, u32 CRC-32 of the length and the data, then the data |

The file with the higher number is the newer one. A file is started with one
more than the other has, and its header is in the flash before the first
block of it is written. littlefs changes a file as a whole when it is closed,
so an interruption leaves the file as it was or as it is to be. The numbers
of two files therefore never match, and no file time is used.

| What happens | What the log does |
| --- | --- |
| A torn or damaged block | Reading leaves the rest of that file out and goes on with the other one. The next append starts a new file if it was the newest one |
| A damaged header | The file counts as empty and is the next one to be used |
| A failed append | The caller is told and may try again. The next append takes its place. After two in a row the next one starts the other file |
| No room | As a failed append. Starting the other file frees its blocks |
| No volume, or one not attached yet | An append fails without touching the flash. Without the attach there is nothing to read |
| The volume erased at run time | The log is empty and goes on as a new one |

A failed file that has no good block yet is started again itself, so a
flash that keeps failing does not cost what the other file holds.

An append is not cheap. littlefs copies the last, partly filled block of a
file to a new one to add to it. On the simulated NAND, with blocks of 128 KB,
pages of 2 KB, files of 256 KB and appends of 640 bytes, one append erases one
block and writes 31 pages on average, 66 at most (`janus.storage_log.cost`).
Gather what can wait and append it at once.

[`tests/storage_log`](../../tests/storage_log/) damages the files, fails
writes and cuts the power at each page of an append and of a change of files.
