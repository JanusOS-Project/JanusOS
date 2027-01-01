# JanusOS from RAM

A RAM image is JanusOS built to run from RAM. JBM takes it over Bluetooth, puts it into RAM and starts it.
It never writes the flash, brings every file it needs with it, and is gone with the next restart, after
which the watch is what it was before. Use it to try a change of your own on a watch that runs the released
firmware, and to bring JanusOS up on a watch that nobody has run it on yet.

It is JanusOS as it is, with the same options, the same brightness and the same applications, but for this:

| | Installed | From RAM |
| --- | --- | --- |
| `/user` | On the flash | A volume of 1 MiB in RAM, empty at each start |
| System files | `/sys` | On `/user`, over whatever `/sys` there is |
| Flash | Written | Only read |
| Boot record | Confirms its slot | Confirms nothing and clears no count of failed starts |
| Version of JBM | [Read from its slot](../architecture/device-info.md#systemboot_manager) and told to the page | Not known: the partition tables are not read |
| Bluetooth address | The watch's | [Another one at each start](../architecture/link-session.md#three-addresses) |
| Version | `0.0.1-1a2b3c4` | `0.0.1-1a2b3c4+ram` |

## Build and load

You need a watch with JanusOS and JBM as [released](release.md#which-file-for-which-watch), a browser
with Web Bluetooth, the [workspace](getting-started.md) and SiFli's example keys, which a package is
signed with.

1. Build the image, for the HK10 Pro Max+ like this:

   ```sh
   west build -b hk10promax/sf32lb525uc6/plus -d build/ram-image main -- \
       -DEXTRA_CONF_FILE="$PWD/main/companion.conf" -DJANUS_RAM_IMAGE=ON
   ```

   For the [HK10 ULTRA3](../hardware/hk10promax.md#the-ultra3) the board is `hk10promax/sf32lb525uc6/ultra3`,
   and the model in step 2 `hk10ultra3`.

   `companion.conf` is what the released JanusOS has too. Without it no phone can be paired with the image.
   Fragments of your own go behind it, separated by semicolons.

2. Make a package of it:

   ```sh
   export SIFLI02_KEYS="$PWD/build/keys"
   python3 -I tools/release/keys.py "$SIFLI02_KEYS"
   node tools/webota/mkpkg.mjs --ram build/ram-image/zephyr/zephyr.bin \
       --model hk10promaxplus -o build/ram-image/ram.zip
   ```

3. Open the page, `python3 -m http.server --directory tools/webota` and then <http://localhost:8000>. Press
   Connect, pick "JanusOS", and press "Restart into JBM".
4. Press Connect again if the page asks for it, and pick "Janus Boot Manager". In its menu it takes
   programs for RAM, and the page shows the card "Run a program from RAM".
5. Pick `ram.zip` under "Run a program from RAM" and press "Run from RAM". It takes seconds, needs no
   charger, and is refused in any other screen than JBM's menu.
6. The page asks for one more press of Connect. Pick "JanusOS": this is the image, at an address the
   browser has not seen. The page proves that it is the watch it was connected to, and there is no number
   to compare again.

For the next try, "Restart into JBM" and go on at step 5.

Look for `+ram` in the version before you load an image, or `+record` or `+pulse` with a
[recorder](../architecture/heart-rate.md#the-recording) in it. An ordinary JanusOS runs from RAM as well, but
nothing keeps it from writing the flash, and it is at the watch's own address. `mkpkg.mjs` warns of one.

A release of JanusOS has such an image ready, [`janus-<model>-<version>-ram.zip`](release.md#which-file-for-which-watch),
to look at a watch without a workspace: go on from step 3 with it.

## What is lost at a restart

Everything the image has kept: settings, resource overrides, the history of steps, the
[power diary](../architecture/power-usage.md) and the phones it was paired with. A restart, a crash,
the watchdog, switching the watch off and an empty battery all end it. JBM then starts the installed
JanusOS as ever, with everything that one has kept. "Restart into JBM", on the page or by the keys,
goes to the menu.

Two things outlive it. The log and the crash record are in the [log RAM](../architecture/memory.md), as those
of any program, until the power is gone. The clock is the watch's: what the image sets it to stays.

A phone has to be paired again at every start of the image, because the image has no key and a new
address. The phone shows it as another watch. Its pairing with the installed JanusOS stays good on both
sides, and the phone comes back to that one by itself. Remove the entries of images that are gone from the
phone's list of devices.

## Why the flash stays as it is

The first of these is enough by itself. The others see to it that nothing tries:

- [`ram_image.overlay`](../../main/ram_image.overlay) protects every block of the chip,
  `protected-blocks = <0 0>`. The driver refuses to erase or write any of it, whoever asks. The build
  stops if another overlay opens it, but for a [recorder's](../architecture/motion-recording.md#recording),
  which has blocks of its own to write.
- [`ram_image.conf`](../../main/ram_image.conf) forbids the driver to make a table of bad blocks,
  `CONFIG_FLASH_NAND_BBM_MAKE_TABLE=n`. A chip without a table is left alone, and there is then no flash device.
- [`from_ram.c`](../../services/confirm/from_ram.c) stands in for the confirmation. An installed JanusOS
  confirms its slot, clears the count of failed starts, formats `/user` for the first time and writes the
  log and the crash record from there on. The image does none of it.
- `/user` is not on the flash, so nothing the system saves goes there.

`CONFIG_JANUS_RAM_IMAGE=y` in `zephyr/.config` says that an image is one of these. The CMake option sets
it, and neither goes without the other.

A clock that was set, the [log RAM](../architecture/memory.md) and JBM's count of its own starts are not in
the flash.

## A watch nobody knows

JBM loads an image on a watch whose model, tables or flash chip it does not know, and the image comes up
there with no `/sys`, with another vendor's data where the partitions would be, and without a flash device.
It asks nothing of the flash, since every file it needs is its own.

What it cannot bring along is a driver. The image has those of the board it was built for. On another
watch with an SF32LB52x and PSRAM in its package the program runs, but the panel, the touch controller, the
sensors, the charger, the motor or the pins may be others. A driver that does not find its chip says so in the
log. Look at that first. A dark screen says nothing about the program: the web page still finds
"JanusOS" over Bluetooth if the radio came up. [Port the board](../guides/porting-a-board.md) next, one
driver at a time, and load each try from RAM. Install nothing on the watch before its own firmware is backed
up and can be put back.

The charger is the one part to think of before the first try. JBM
[leaves it alone](../architecture/boot-manager.md#the-charger-of-a-watch-jbm-does-not-know) on a watch it does
not know, but a program from RAM has a charger driver of its own. One built for the HK10 sets the charger up as
it starts, with the HK10's limits, 4.35 V for the battery among them, and an ETA4662 on another watch takes them
as well. The image of a release is such a program. For a watch nobody knows, build the image with
`-DCONFIG_CHARGER_ETA4662_AS_FOUND=y`, and in a program of your own do not call `eta4662_set_up()`
([charger_eta4662.h](../../drivers/include/janus/drivers/charger_eta4662.h)) before you know the battery. The
driver then writes nothing: the battery and the charger still read, and charging goes on or stays off as it was.
It leaves the charger's interrupt alone too, so JanusOS sees the watch put on the charger only when it next
reads the battery.

## Without a hand on the watch

An image that hangs, or whose Bluetooth does not come up, keeps a watch that nobody can restart. With a lease,
an option for tests that a release refuses, it gives the watch back to JBM by itself. Put these lines into a
fragment of your own:

```
CONFIG_POWEROFF=n
CONFIG_JANUS_RAM_TEST_LEASE_S=300
CONFIG_JANUS_RAM_TEST_LIFE_S=3600
```

The image then restarts the watch once no client that the watch's user has allowed was connected for 300 s,
counted from its start and again from when the last one is gone ([ram_lease.c](../../main/ram_lease.c)). One
that is connected and not allowed does not count, nor does a phone that is only paired. While an allowed one is
connected the image stays, but no longer than the lifetime in the third line: 3600 s after its start it restarts
the watch whoever is connected. Leave that line out, or give 0, for no such limit. The image looks once a second,
which wakes the watch from its sleep: do not measure the power with such an image.

With the lease the configuration fails without the first line, and with a lifetime or a fault it fails without the
lease. Look for the lines in `zephyr/.config` before you load the image. Its log has `restarts after 300 s without
an allowed client` as it starts, and as it ends either `no allowed client for 300 s` or `up for 3600 s`.

- "Power off" in the power menu is refused, with a line in the log.
- The image asks for JBM's menu as it starts, and not as it ends, so that the menu comes after every end and not
  the JanusOS that is installed. Only a crash or a hang in a driver's start comes before that. A watch without
  JanusOS has JBM's menu then, too.
- JBM cleared its count of starts when it started the image, so the start after it is the first that counts.
- The client has to be allowed again in JBM. Only "Restart into JBM" hands its key over.

| What happens | What restarts the watch | When |
| --- | --- | --- |
| Nobody connects, Bluetooth does not start, or JanusOS stops or hangs in a way the watchdog does not see | The lease, in the interrupt of a timer that runs before any driver starts | The lease, and up to 1 s more |
| An allowed client stays connected, or seems to because the Bluetooth host hangs | The lifetime, in the same interrupt | The lifetime, and up to 1 s more |
| A fatal error, in a driver's start too | The error's handler | At once |
| A hang before `main()` | The watchdog, started anew by the first code of the image and fed by nobody until then | Within 8 s of the start |
| A thread that the watchdog watches does not check in | The watchdog, which is fed no more | Within 4 s and then 8 s |
| A hang that keeps the watchdog's own thread from running, or with interrupts locked for good | The watchdog | Within 8 s, or 120 s if the watch was idle with a dark screen |

What is left without a lifetime: a Bluetooth host that hangs while an allowed client is connected, with the rest
of JanusOS alive, does not hear of the connection's end, and the image takes the client for connected.

To see on a watch that each of these leads back to JBM, have the image fail on purpose
([ram_fault.c](../../main/ram_fault.c)), so many seconds after its start:

```
CONFIG_JANUS_RAM_TEST_FAULT_CRASH=y
CONFIG_JANUS_RAM_TEST_FAULT_S=30
```

| In place of `_CRASH` | The image |
| --- | --- |
| `_HANG` | Hangs with interrupts on, in a thread above all others. It feeds the watchdog itself, so that only the lease can end it |
| `_HANG_LOCKED` | Hangs with interrupts locked, for the watchdog to end |
| `_NO_RADIO` | Goes on without Bluetooth, from its start on |

With 0 s it fails before `main()`.

## A display nobody knows

A watch without one of the panels that JanusOS has drivers for runs without a screen. `probe`, on the
[development shell](../../shell/shell.conf), works such a panel's bus by hand, to find its ID and try an init
sequence a command at a time. It needs the shell, [the lease](#without-a-hand-on-the-watch) and

```
CONFIG_JANUS_RAM_TEST_PROBE=y
```

| Command | Effect |
| --- | --- |
| `probe pins` | Each pad's register, function, pull, drive and input enable, and a GPIO's output and level. Only reads |
| `probe chip` | The chip, the memory in its package, how that runs, the supplies and the clocks. Only reads |
| `probe i2c [BUS [FIRST]]` | The addresses that answer a read of one byte, from `FIRST` (`08`) to `77`, on each bus or on one |
| `probe lcd open [HZ]`, `close` | Takes the bus, for writes and pixels at `HZ` (10000000), and gives it back. Refused when a driver has found its panel |
| `probe lcd power on\|off` | The supplies, with the reset held |
| `probe lcd reset [LOW_MS HIGH_MS]` | A reset (`10 120`) |
| `probe lcd read CMD LEN [DUMMY]` | `03 00 CMD 00`, then `LEN` bytes, after `DUMMY` clocks |
| `probe lcd read1 3\|4 CMD LEN [DUMMY]` | The same as an SPI panel with 3 wires has it, or with 4 and D/C on D1 |
| `probe lcd write CMD [BYTES...]` | `02 00 CMD 00`, then the bytes, or a zero without any |
| `probe lcd fill X Y W H RGB565` | `2A`, `2B` and `2C` with one colour, on four lines |
| `probe lcd te [MS]` | The edges of the tearing effect signal in `MS` (1000), and their period |

`CMD`, `BYTES`, `FIRST` and the colour are hexadecimal, all other numbers decimal. Bytes may be written together,
and a `CMD` above `ff` is sent with 16 bits. The pins are those the board gives its own display, so a panel that is
wired otherwise stays silent.

The CPU clocks a read itself, once with pull-ups and once with pull-downs, and prints all four lines: one that
follows the pull `floats`, and nobody drives it. A panel has to be powered, reset and told its pixel format
(`probe lcd write 3a 55`) before it shows a fill:

```
probe lcd open
probe lcd power on
probe lcd reset
probe lcd read da 3
```

## Options

| Option | Effect |
| --- | --- |
| `-DEXTRA_CONF_FILE=...;main/usage.conf` | The [power diary](../architecture/power-usage.md), kept as long as the image runs. The version ends in `+ramtrace` |
| `-DJANUS_TEST_RAM_STEPS=<name>`, `-DJANUS_TEST_RAM_HAPTICS=ON` | A [watch test](testing.md#step-tables-on-the-watch) in the image. Its screen is dim |
| `-DJANUS_TEST_STEPS_LANGUAGE=<en\|zh>` | The language the tables `daily_speed` and `ui_speed` run in, whatever the watch is set to |
| `-DJANUS_RAM_IMAGE_SUBSET_FONTS=<families>` | The font families to cut, `noto-sans-sc` by default |
| `-DJANUS_RAM_IMAGE_SKIP_FONTS=<families>` | The font families to leave out, none by default |
| `-DCONFIG_CHARGER_ETA4662_AS_FOUND=y` | The charger is only read, for [a watch nobody knows](#a-watch-nobody-knows) |
| `-DCONFIG_POWEROFF=n -DCONFIG_JANUS_RAM_TEST_LEASE_S=<s>` | The watch goes back to JBM [by itself](#without-a-hand-on-the-watch) when no client is there |
| `-DCONFIG_JANUS_RAM_TEST_LIFE_S=<s>` | And so long after its start, whoever is there |
| `-DCONFIG_JANUS_RAM_TEST_PROBE=y` | Shell commands for [a display nobody knows](#a-display-nobody-knows) |

## The volume

The [overlay](../../main/ram_image.overlay) gives `/user` a simulated flash of 1 MiB in RAM. Before anything
is read from it, the storage thread puts every declared system file there
([ram_image.c](../../main/ram_image.c)): pages, language packs, faces, images, the font stack and
styles, and each font family with its generated description. `/user` lies over `/sys`, so the image
runs on a watch whose `/sys` is older, foreign or missing. Fonts come from the volume alone: a family that only
the flash has is not looked for. If the files do not all go in, the volume counts as not mounted, and the
image goes on with `/sys` or shows the recovery view.

The whole of `noto-sans-sc` takes 6.7 MB, so the volume carries it cut down. At configuration
[`tools/gen_font_subset.py`](../../tools/gen_font_subset.py) cuts each file of such a family to what the
system's own text can show: every character of the system's and the faces' language packs, the faces'
names, the page literals and the text of each `Repeat`'s items, collected by the font check's own code
(`tools/check/fonts.py`), plus U+0020–U+007E and what the text path draws by itself (U+25A1 for an emoji,
U+2026, U+2014). It keeps a fixed set besides, whatever the text: CJK Symbols and Punctuation
(U+3000–U+303F), the full width forms of ASCII (U+FF01–U+FF5E) and the 100 Han characters of GB 2312 most
frequent in modern Chinese by Unicode 17.0's kHanyuPinlu counts, a list fixed in the tool, about half of
the Han characters of running text. It takes these as far as the file has them, about half of the
result from the text. Configuration prints the counts and the size of each weight. Each file keeps its
outlines, its names and its head, hhea, OS/2 and horizontal metrics, so lines are as high as with the
whole family, and its tables stay in streaming order. `gen_font_family.py` then describes the cut files,
under the family's own ID and file names. The RAM copy of `fonts/stack.txt` is the system's.

Chinese therefore works. Text that is neither among the shipped strings nor in the kept set, such as a rare
character in a name typed or received at run time, shows missing glyphs in an image and only there. The cut
needs fontTools (`tools/setup.sh`). Configuration says so when it is missing, and prints the release it cut
with.

A font over `CONFIG_JANUS_STAGE_FONT_KB` is staged as its index with outlines read on demand, a smaller one
whole. `ram_image.conf` lowers it from 384 KiB to 48 KiB, so that each font is staged as its original is
on `/sys`: the cut files as their index, like the whole family, and the other fonts whole, the largest 37,116
bytes. Configuration fails when a font, cut or not, is on the other side of 48 KiB than its original is of the
default, which it reads from `gui/Kconfig`, and reports both margins: the largest font staged whole and the
smallest staged as its index, and how far each is from the threshold. The kept set makes each cut file
larger than every whole font whatever the shipped text.

A family in `JANUS_RAM_IMAGE_SKIP_FONTS` has neither its directory under `fonts/` nor its `script.*` mappings
in the RAM copy of `fonts/stack.txt`. Keep the default script order. The resolver skips an unmapped
script, but a mapping to a missing family invalidates the whole catalog. A family in both lists fails the
configuration.

Configuration reserves space for generated files and rejects files that take more than three quarters of the
volume. The build checks the final byte count as well.

## Verification

The [image's tests](testing.md#the-ram-image) load it through a JBM in QEMU, on a flash that is blank,
foreign, only read or of no size, and compare the flash byte for byte. On a watch, look for `runs from RAM,
confirming nothing` and `volatile user volume ready` in the log, with the count of files.
