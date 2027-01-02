# HK10 Pro Max family

The [board directory](../../boards/hk/hk10promax/) has a shared hardware
description, separate storage layout and three board targets.

| Board argument | Watch | Nominal NAND capacity | Panel |
| --- | --- | --- | --- |
| `hk10promax/sf32lb525uc6` | HK10 Pro Max | 128 MiB | ILI8688F or FT2308, 410 by 494 |
| `hk10promax/sf32lb525uc6/plus` | HK10 Pro Max+ | 256 MiB | ILI8688F or FT2308, 410 by 494 |
| `hk10promax/sf32lb525uc6/ultra3` | HK10 ULTRA3 | 128 MiB | SH8603, 412 by 496 |

Confirm chip identification and geometry independently. A model string or
the ability to load a RAM image gives insufficient evidence for writing a
partition. Inspect the effective partition layout in each build.

## Trace a peripheral

- The [shared description](../../boards/hk/hk10promax/hk10promax.dtsi)
  chooses ILI8688F for display and describes an alternate FT2308 panel.
  Both declare 410 by 494 pixels. Inspect the active panel and its MSPI
  frequency before attributing a refresh problem to LVGL.
- The FT3168 touch controller uses I2C. The shared description uses the
  compatible FT5336 interface. The [JanusOS overlay](../../main/boards/hk10promax.overlay)
  and the [JBM overlay](../../jbm/boards/hk10promax.overlay) select the
  dedicated FT3168 driver. PA30, one of the panel's two supplies, powers the controller too,
  even with the panel held in reset. Without it a reset does nothing. A controller that
  was not reset with its supply on answers `0xFE` in every register. JanusOS gives the pin to
  a regulator that the driver takes. JBM must not drive it before it has counted its start, so it
  defers the driver until the panel is up. Inspect each generated tree when debugging
  coordinates or wake behavior.
- GPIO keys report presses separately from the crown's two rotation phases.
- The ETA4662 charger uses I2C3 at 100 kHz, address `0x07`. JBM and JanusOS
  reset the I2C controller at startup to clear any transfer state left
  by the previous image. Reset
  line 40 selects bit 8 in the second bank. If the first read encounters
  a busy bus, I/O failure or timeout, the driver requests a bounded bus
  clear before retrying once. It never replays setup writes. PA27 is the
  active-low interrupt input with a pull-up. Keep it as an input.
  JanusOS sets the charger up as its driver starts. JBM is built with
  `CONFIG_CHARGER_ETA4662_AS_FOUND`: its driver writes nothing until JBM
  asks for the setup, on a watch it
  [knows](../architecture/boot-manager.md#the-charger-of-a-watch-jbm-does-not-know).
- The SC7A20H accelerometer of the Plus and the ULTRA3 is on I2C2, address `0x19`. On the ULTRA3 two
  more chips [answer there](#the-ultra3). LDO3
  supplies it and the panel. Without LDO3 both lines of the bus are low, and
  the bus has to be [recovered](#the-accelerometer-after-a-power-off) before
  the first transfer.
- The [heart rate sensor](#the-heart-rate-sensor) is on the same bus and supply, address `0x39`, with a
  lamp on PA37, active high. Seen on the ULTRA3. The Pro Max and the Pro Max+ have it by what their own
  firmware does.
- The voltage divider feeds an independent ADC gauge. A voltage reading
  alone cannot establish whether an external supply is present or the
  battery is charging. Check both input and charge status in register
  `0x08` before interpreting the percentage. A bench configuration changes
  how the software interprets the supply.
- MPI provides the external memory interfaces. Keep execution memory and
  NAND geometry separate when diagnosing a boot issue.

## The accelerometer after a power-off

A power-off switches LDO3 off. Measured on a Max+ board, with LDO3 off for
200 ms and on again, 50 rounds. I2C2 was started while its lines were low, as
after a power-off:

| After the supply | Result |
| --- | --- |
| The pins moved by hand | The ID comes after 586 to 589 µs |
| A read by I2C2 at once | 50 of 50 fail, `-EIO` after 31 ms |
| Then a recovery, 5 ms and a second read | 50 of 50 answer. The recovery takes 107 µs |
| The first read by I2C2 after 5 ms | 50 of 50 fail, `-EIO` |

The chip is ready long before the 5 ms are over. What fails is the
controller. It takes lines that are low for a bus in use and goes on so when
they are up: the status `0x00000800` in the bus driver's log is `I2C_SR_EBB`,
the external bus busy. Any device whose supply is switched off with its bus
needs the same: the supply, its time, `i2c_recover_bus()`, then the first
transfer. The [driver](../architecture/drivers.md#wrist-accelerometer) does so.

### A read that is cut off

A restart resets I2C2 and not the chip. Measured on a Max+ board, with reads of
the ID (`0x11`) that the controller's reset cut off every 3 µs:

- The chip keeps its place in the byte. Where that is a 0 it holds SDA down.
- It keeps it, and its registers, over 2 s without LDO3. Switching LDO3 off
  does not free the bus.
- A NACK does not end a read. The chip leaves the first bit after it up and
  goes on with the next byte. Only a START or a STOP ends it.
- The controller's bus reset (`I2C_CR_RSTREQ`) shows nine clocks in `I2C_BMR`
  and moves the chip on by ten, without a STOP. So the chip is one bit further
  after each reset. After two of them it still held SDA in 4 of 44 cuts, and in
  2 of these SDA had been up before.
- One clock at a time until SDA is up, then a START and a STOP while SCL stays
  up, freed it after 0 to 4 clocks each time. A byte of zeros can take nine.

## The heart rate sensor

A light and a receiver in the back of the watch, and a second lamp beside them that PA37 lights.

| | | From |
| --- | --- | --- |
| Address, and that it is this chip | `0x39` on I2C2. Register 0x85 reads back what is written | Measured on an ULTRA3 |
| Registers, times and counts | [Heart rate](../architecture/heart-rate.md#the-sensor) | The same |
| PA37 | High: 70 counts more with the watch on a table and its own light off. Low: none | The same |
| The values of a measurement, and the limits that tell skin | 0xc7, 0x08, 0x0f and 0xf0 in registers 0x81, 0x82, 0x83 and 0x85. JanusOS has [0xfe](../architecture/drivers.md#a-reading-every-40-ms) in the last | The watch's own firmware |
| On the Pro Max and the Pro Max+ | The same chip on the same pins | Their own firmware. Nobody has looked at one yet |
| Its name | BD1688 | The firmware. There is no data sheet, and who makes it is not known |
| The color of the second lamp, its current and who sets it | Not known. It is lit for 40 ms a second and never longer | |
| What it draws while it is stopped | Not known | |

LDO3 supplies it or its bus. It keeps its registers over a restart, as was seen, and so a light that was on stays
on: [both JBM and JanusOS](../architecture/drivers.md#dark-whatever-happens) put it out as they start.

## The ULTRA3

Its board is the Pro Max+'s but for the panel, and its NAND has the size of the Pro Max's. It needs a JBM
built for it: a JBM installs only on watches
[whose screen it can drive](../architecture/boot-manager.md#the-watches-a-jbm-serves). JanusOS has run on it as
a [RAM image](../development/ram-image.md). Nothing has been installed on one yet.

What its own firmware says of itself and its flash, as JBM reads it:

| | |
| --- | --- |
| Name, number, version | "HK10 ULTRA3", 5657, 2.03 |
| Slot A, which the table at 0x0 runs | 0x2c0000, 0x360000 bytes |
| Slot B | 0x620000, 0x360000 bytes |
| Boot loader | 0x60000, 0x10000 bytes |

Once it is [taken over](../architecture/boot-manager.md#taking-the-watch-over) its flash is laid out as
every other watch's.

What is known of its panel, and how:

| | | From |
| --- | --- | --- |
| Driver IC | SH8603 | The watch's own firmware, which has no other driver |
| Size, areas | 412 by 496, each side on multiples of 4 | The same |
| Pins, reset, supplies | Those of the Pro Max+ | The same, and the panel works with them |
| After a reset, before any command | `0A` reads `08`, `0C` reads `77`, `DA` to `DC` read 0, on D0 | Measured on one watch |
| After the init sequence | `0A` reads `9C`, `0C` reads `55`, `0E` reads `80` | Measured |
| Tearing effect | Every 20.3 ms, 49.2 Hz, rising on PA02 | Measured |
| Bus | 48 MHz, reads at 2 MHz | The firmware, and the driver works with them |
| Picture | Complete, with the right colors, nothing cut off at the edges | Seen on the watch |
| Brightness | `51` with one byte | The firmware, and seen on the watch |
| Touch | Right in all four corners, 412 by 496 | Tried on the watch |

Not tried is whether the outermost two columns and rows are behind glass: the watch's own pages are 410 by
494 from the top left.

The IC has no ID of its own, and another one could answer the same after a reset. So its
[driver](../../drivers/display/display_sh8603.c) is in this variant's programs only, and the variant has no
other panel. Do not add it to the Pro Max or the Pro Max+ as a third one to try.

The GUI runs at the panel's 412 by 496, as the screen's size and alignment come from the chosen display. What a
page sizes in percent or aligns to an edge grows with it, the rows of Settings for one by two pixels, and what
stands in the middle is in the middle. What it places by numbers from the top or the left stays where it is on the
other watches. The simulator has this screen as well
([how](../development/testing.md#the-ultra3s-screen)).

What else is on the board, and how it is known:

| | | From |
| --- | --- | --- |
| Third key, opposite the crown | PA25, high while pressed | Pressed on the watch. JanusOS logs it and has no use for it yet |
| Magnetometer | AF8133 on I2C2, address `0x1c` | It answers; the name is from the watch's own firmware. No driver |
| Heart rate | [BD1688](#the-heart-rate-sensor) on I2C2, address `0x39`, and a lamp on PA37 | Measured; the name is from the watch's own firmware |
| Key that turns the watch on | PA26, the crown | The firmware |

Its programs set the charger up and scale the processor's clock as the Pro Max+'s do:

- The battery is charged to the same 4.35 V. The watch's own firmware sets the charger up by the same 20 writes
  as the Pro Max+'s, its table of the battery's voltage is the same to the byte, and the chip read `c8` in
  register 4 under it, which is 4.35 V. It turns itself off at 3.55 V, too.
- `CONFIG_SF32LB52X_DVFS` and the CPU governor are on, as the SoC and the PSRAM in its package are the same. An
  image built for the Pro Max+ has run so on an ULTRA3 many times, for up to half an hour.

Review [SoC integration](sf32lb52x.md), [storage](../architecture/storage.md)
and the [porting guide](../guides/porting-a-board.md) before adding a variant.
