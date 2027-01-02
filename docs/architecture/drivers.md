# Driver ownership and the Zephyr device model

Start with the peripheral's consumers and the API they need. Inspect the pinned
Zephyr tree, bindings, enabled drivers and generated device tree before adding
code. Keep one owner for a register block, its interrupt and its power state.

## Choose the integration point

| Situation | Change | Example |
| --- | --- | --- |
| Supported device and API | Configure the node, pinctrl and Kconfig | GPIO keys |
| Existing upstream driver lacks one behavior | Extend the driver in a focused [patch](../development/upstream-patches.md) | SF32LB ADC interrupt handling |
| API exists, device support is missing | Implement a Zephyr driver in this module | [LCDC as an MSPI controller](../../drivers/mspi/mspi_sf32lb_lcdc.c) |
| No subsystem covers the operation | Document the missing semantics and define a narrow Zephyr device API | [NAND page and spare area access](../../drivers/include/janus/drivers/nand.h) and [composition](../../drivers/include/janus/drivers/blit.h) |

A CMSIS register layout, chip table or constant is data. Calling a vendor HAL
to initialize clocks, submit work or acknowledge interrupts gives it control
over hardware state. Keep such calls out of applications, services, GUI code
and board startup. Prefer Zephyr clocks, resets, pin control, interrupts and
device power management. Never let two implementations program the same block.

## Lessons from the display path

The panel owns its initialization sequence, address window and frame sync.
The controller owns bus timing, transfer completion and the DMA boundary.
The LCDC driver marks the device busy from the clock lookup through the
last packet or timeout recovery. It reads its input clock through clock
control for each transfer, including after a rate change. Derive divisors
from that rate and check the resulting bus frequency. A CPU frequency copied
from a board specification can produce the wrong transfer rate.

The ILI8688F and SH8603 drivers own panel reset, rail switches, regulator votes and
the tearing effect interrupt. The LCDC driver owns the bus interrupt,
clock and pin control. The display worker can suspend this pair only after
the GUI has finished rendering and the final transfer has completed.
A busy panel keeps its controller running. Before disabling the clock,
the controller releases any GPIO outputs left by a register read and
applies its sleep pin group. Restore the controller before resetting the
panel. A resume failure preserves completed steps for the next attempt.
Check this order with [the device PM tests](../../tests/display_pm/).

The GUI attaches the requested brightness to each submitted update.
At the end of a frame the display worker uses Zephyr
`display_set_brightness()` only for changes and reveals. The panel
drivers retain the last successful level while blank and apply it
as the panel turns on. A missing brightness capability leaves the
driver default intact. The lowest interactive setting remains visible.
A failed adjustment retries on the next frame.

While lit, the panel drivers enable the TE GPIO interrupt for a pending
transfer only. They disarm it on the edge and on timeout. A static frame
therefore has no recurring synchronization request. Frame profiling now
measures intervals between requested edges.

A panel driver reads what its IC is before it sends it anything else, and fails with `-ENODEV` if
it is another. A board whose panel is one of a few lists them all, and the first that comes up is the
screen. The [SH8603](../../drivers/display/display_sh8603.c) is the exception: it has no ID, and what it
answers after a reset is not its alone, so it is its board's [only panel](../hardware/hk10promax.md#the-ultra3).
As no other driver waits for that panel, one that does not start keeps its supplies, and the shell's `lcd`
command still reaches its registers.

A panel is lit with every pixel known. Going dark, the panel drivers forget what
their memory holds. They then count the rows written from the top down, whether the frame comes
in one write, as JanusOS sends it, or in strips, as JBM does. `display_blanking_off()`
shows that frame. If a row is missing it clears the memory to black first.

A successful transfer can still produce a black screen. Check layer opacity,
pixel format, source cache visibility and panel state independently. The
RGB565 path needs an opaque source layer. Test the first full frame after
blanking and several partial frames, including a timeout and the next transfer.
[The panels' tests](../../tests/panel/) run each driver, the screen and LVGL on a simulated
bus and compare what the panel's memory holds once it is lit. For the SH8603 they hold the
commands too, to the byte and with their waits.

## Changing the HCPU rate

Use Zephyr CPUFreq to select a devicetree P-state. The SF32LB52x RCC
driver reads the live clock tree. On boards using clock-only scaling it
switches between DLL1 and HXT48 and leaves the supply and MPI parents
alone. The SRAM suspend path separately gates and restores the DLLs.

With `CONFIG_SF32LB52X_DVFS`, the SoC owns the complete transition. Its
revision 3 path requires two ordered factory trims. A failed qualification
leaves the boot point in place. Quiesce clients before the request. Under
interrupt exclusion the setter checks DMA and peripheral activity again.
Clock-dependent transfers must hold their latency requirement throughout.
A temporarily busy bus can decline a request before any supply changes.

The SysTick callback cleans and invalidates the data cache after saving
its own return address and the timer frame. No further store is allowed
before switching stacks. Cleaning earlier leaves live frames in dirty
cache lines while the supply and memory timings change. The layout test
checks the compiled path into the SRAM trampoline.

The clock handoff runs from the PM region on a private stack, including
when called from an interrupt. During the handoff SysTick uses a long
reload. The elapsed cycles at each intermediate rate contribute to the
original deadline. The controller parks both MPI parents on the 48 MHz
source and uses HXT48 for both the low run states and the transition.
The ready bit on the high-speed RC oscillator does not establish its
frequency. Keeping the peripheral crystal request also gives SysTick a
known rate. The controller verifies DLL lock before selecting a faster
source. The D states share a supply register bank, so
switches between them cross S0 while both MPI controllers remain parked.
Voltage increases precede frequency increases. The memory driver uses
[the boot timings](../../drivers/memc/sf32lb_opi.h), calibrates the OPI
delay and verifies MR0, MR4, the chip vendor and a line of the load image
before returning. The NAND prescaler stays at five for the entire
transition. Even a transient 288 MHz parent respects its 57.6 MHz limit.
If the requested change fails, the controller restores and checks the
previous point. A failure to reestablish safe memory requires a reset
from SRAM.

## Executing while PSRAM sleeps

The [boot-time PSRAM driver](../../drivers/memc/memc_sf32lb_psram.c)
configures the memory window before another image runs from it.
The [retention callbacks](../../drivers/memc/sf32lb_retention.c) operate
during the SoC power and frequency handoffs. They validate OPI mode and the vendor ID,
reject active DMA or command sequencing and check the completion flag
on each manual command. The mapped controller can report busy even while
the CPU operates entirely from internal SRAM. A successful vendor read
and a full-array MR4 setting are required before changing refresh or
writing MR6 to enter half sleep. Resume
pulses chip select and waits at least 150 microseconds before restoring
and checking MR4. The HCPU owns the timing registers throughout. No
normal Zephyr device resume callback can perform this transaction from
an external stack.

The JanusOS overlay dedicates 16 KiB starting at `0x20061000` to the
critical code and a 2 KiB stack. Keep EPIC scratch, the warm loader and
retained logs below that region and the boot trampoline and mailboxes above it. A function
called with memory unavailable must execute entirely in that area.
Check linked branches, linker veneers and the load image with
[the layout test](../../tests/scripts/sleep_layout.py). See
[retained idle](power-management.md#retained-idle) for entry conditions.

## Composition devices

The pinned Zephyr display API presents pixels and its DMA API moves
buffers. Neither describes a transformed foreground over a background
through an optional mask. The small [blit device API](../../drivers/include/janus/drivers/blit.h)
keeps those operations in one kernel submission. No LVGL objects cross
this boundary. The JanusOS board overlay enables the engine and selects
`janus,blitter`. The boot manager leaves the node disabled.

The [LVGL adapter](../../screen/draw/adapter.c) chooses work and retains the
buffers. A device can reject geometry during a side-effect-free check and
must validate again on submission. All cache lines covering the output,
including row gaps, are reserved until collection. Only the submitter can
collect. A poll that returns `-EAGAIN` leaves ownership unchanged. A final
collection returns any requested timing sample before freeing the device.
On timeout the driver stops the engine, clears the pending interrupt and
invalidates the output. Its pixels may be incomplete. For a blend, recover
from the original background or discard the private staging tile.

The [SF32LB implementation](../../drivers/graphics/epic.c) binds registers,
clock, reset and interrupt from each device node. Zephyr owns the device
and reset path. Only the register definitions come from the vendor
module. Neither the EPIC nor EZIP runtime is selected by this driver.
A canvas targets the first clipped output pixel. A base layer supplies
the original background and a video layer blends RGB565, ARGB8888 or
colored A8 pixels. An optional destination-space A8 mask modulates the
video layer. For a translucent fill, the engine samples the previous
destination over a solid color with complementary coverage. In the same way it lays an
RGB565 or ARGB8888 foreground over a `plain` background, the job's color, and leaves the
destination unread.

[Transform setup](../../drivers/graphics/transform.c) places rotated
input and pivot in a positive coordinate space. Each sampling axis
advances in 16.16 source pixels per output pixel. Clipping changes the
initial phase. The validator rejects unrepresentable positions before
any output can change. Completion is asynchronous. The interrupt handler
acknowledges EOF, masks further notifications and wakes the submitter.
The owner performs cache invalidation and releases the device.

Runtime PM controls the clock through synchronous Zephyr device actions.
A hardware transaction marks the device busy before cleaning caches.
The platform checks this flag before changing CPU frequency or stopping
the system clock. The submitting thread clears it after cache invalidation
and the matching runtime put. An independent runtime reference can keep
the engine powered between jobs. Without runtime PM, a submission gates
the clock directly and rejects access to a suspended device. Empty jobs
do not start the engine. Reset and lost-interrupt recovery run with
the clock enabled.

Before replacing a backend, compare clipped fills, blends, masks, scaling,
rotation and invalid inputs against software. Verify timeout recovery, cache
coherence and repeated submissions on the board. Record image differences,
frame times and memory cost. See [Adding a driver](../guides/adding-a-driver.md).

## Dedicated touch bus

The SF32LB I2C driver provides device PM on buses with a sleep pin group.
A transfer or bus recovery holds the controller mutex. Suspend takes it
without waiting and rejects a busy controller. While suspended the unit
cannot drive the pads and I/O returns `-EHOSTDOWN`. Apply the active pin
state before re-enabling the unit. Leave shared buses under the control of
their common owner.

The watch overlay gives the panel and FT3168 a shared fixed regulator
on PA30. The display enables this rail after PA01. The screen worker
acquires the inputs in reverse order after panel startup. For devices
with `zephyr,pm-device-runtime-auto` it takes a runtime PM reference.
Other dedicated devices use suspend and resume actions. A second
runtime consumer can keep scanning after the display drops its reference.
This also works with the panel left powered during idle.

FT3168 uses `pm_device_driver_init()` and acquires its own regulator
and I2C runtime references on resume. Its suspend callback serializes
with the last scan under a bounded lock. It drops the bus reference
before releasing the supply. The I2C driver owns pin configuration.
Only the dedicated touch bus enables runtime PM on the watch. Optional
touch wake keeps the regulator's reference across suspend, and drops the
bus reference all the same. The live GPIO and retained edge use the same
atomic gate and submit work without performing I2C from an ISR.

The FT3168 tells up to two contacts, each with a number it keeps until it
lifts. The input device reports one, so the driver follows the first one down by
its number, wherever the controller lists it. Taking the first in the list
instead would make the touch jump across the screen when the hand beside
the finger is seen too, or a second finger comes down as the first lifts.
Once the followed contact is gone the touch is released, and another that is still
there is a new press. Two contacts are not an error; only a frame
that makes no sense three times in a row resets the controller. The log says that
once. The driver tries again at once, then every second for half a minute, and then twice a
minute until the controller answers: a bus held low takes the system work queue some 90 ms each
time. A suspend and a resume start afresh. The
[emulated FT3168](../../drivers/input/emul_ft3168.c) has the supply and the reset
as the chip does: it answers `0xFE` until it was reset with its supply on.

JBM has the controller without device power management and without a regulator, as its
supply is the panel's. It starts the device once the panel is up, and takes it down with
`device_deinit()` before it starts another program.

A contact that is there as the driver resumes lay on the glass while the screen was
dark. It is not reported until it lifts, as it is no one's answer to what the screen
shows. The controller may take a few scans to find it, so the first three frames count
as that time. A reset while the touch is in use is not such a resume.

## Rotation and buttons

The GPIO crown driver disables the phase interrupts before applying
the sleep pin state. It re-reads both levels before tracking resumes
and discards any travel during suspension. The separate GPIO keys
remain armed. With runtime PM enabled, Zephyr suspends `gpio-keys`
during initialization. On SF32LB select `zephyr,suspend-action = "none"`
to keep the pads configured. The driver still disables the interrupts.
The default port takes one runtime reference for the UI lifetime before
starting the display. If acquisition fails, leave the UI and recovery
link accessible and report the missing wake source. Check the first
complete movement after wake on hardware.

Timer-idle ports using directly attached buttons register an additional
Zephyr GPIO callback on each input. It reads the asserted level from
the local controller and posts the same display request used by retained
edges. It never configures pins or generates UI clicks. Only `gpio-keys`
reports ordinary key events. Use this path only where GPIO reads are
safe in interrupt context. Registration failure disables automatic
blanking.

With phase reporting enabled, each full turn through the four contact
states produces four phase events and one wheel step. Size the shared
input queue for a burst plus keys and touch. Keep per-step logging at
debug level so immediate log output does not hold up the input thread.

## RTC calendar

On SF32LB, a cold RTC can expose a plausible date with a stopped time
counter. The Zephyr driver checks the initialization flag and the full
reset snapshot before returning `-ENODATA`. The time service can then
seed the calendar from `CONFIG_JANUS_TIME_DEFAULT_EPOCH`. The seed
only starts the clock. A time source still has to set the current UTC
time. A running calendar survives software restarts.

The driver bounds initialization and shadow synchronization, reads a
paired time and date, and converts the subsecond count using DIVB.
Synchronization can wait for the first subsecond count after
initialization, 4.2 ms on this watch. Its limit is in uptime: one counted
in CPU cycles, as `WAIT_FOR()` counts, ends early when the governor
raises the clock meanwhile. Give a wait in a driver ten times what the
hardware needs, or count it in uptime.
The RAM register test covers error handling and conversion. On hardware,
check that two successive minutes are delivered, including while dark,
and that a restart preserves the calendar and backup words.

With `CONFIG_RTC_CALIBRATION` the SF32LB driver converts a correction in
parts per billion to a fractional prescaler. It reads the correction
back from the live divider. The LRC10 reference is
`CONFIG_RTC_SF32LB_LRC_HZ` (9,800 Hz by default). A positive correction
speeds up a slow calendar. The driver enters initialization mode to
latch the divider. Leaving that mode loads the calendar from its direct
registers and starts the second again. While the chip is in deep sleep those
registers stay behind, by as much as the sleep was long. The driver
therefore reads the stopped calendar from the system mirror, always writes
it back in full and restores the fraction of the second with a shift. The
backup words stay as they are. A competing update or pending shift returns `-EBUSY`. Verify elapsed time
against an independent reference after the first screen-off measurement
and again after a warm restart.

## Analog and debug peripherals

The SF32LB ADC owns its reference, channel slots and shared RF session.
The voltage divider and composite gauge each hold the next device
through Zephyr runtime PM. Callers can group readings without knowing
the ADC channel or supply topology. A failed resume aborts the batch.
The ADC keeps the shared bandgap and other devices' configurations.
The ADC drops a few conversions as its reference returns, and sleeps
while they last. Battery readings come from a thread above the GUI's:
a driver that spins there stops the picture.

The SF32LB polled UART can park its pads and gate its clock between
runtime references. This requires a sleep pin group and consumers that
use runtime PM. Zephyr console and UART logging provide those references.
Continuous reception, DMA and interrupt-driven UART users need a different
lifetime and keep the original behavior.

## Bluetooth transport

The mailbox is the HCI device. Its devicetree power constraints cover
outstanding commands and ACL fragments in the Zephyr host. The SF32LB
driver also holds them while processing an interrupt, assembling a packet
or waiting for space or acknowledgement in the shared ring. It relies
on the existing IPC driver for queue access and rechecks the local
signal and queue state before releasing the constraint. A partial packet
keeps its buffer until completion or teardown. Backpressure uses bounded
delayed retries, then waits for the next controller or producer event.

Do not poll a sleeping peer's SRAM from a board idle hook. Handle any
new transport's unacknowledged data inside the driver. The connection
policy only consumes negotiated Bluetooth parameters.

## GPIO wake sources

Use `GPIO_INT_WAKEUP` in the device's interrupt flags and
`gpio_pin_interrupt_configure_dt()` in the driver. On SF32LB52x,
PA24 through PA44 support rising, falling and both-edge wake. PA24
through PA27 are also the RTC PBR0..PBR3 pads: while HPSYS pads are
isolated in deep sleep, arming one of those pins enables its `RTC->PBRnR`
input path and mirrors the pad's pull settings from `HPSYS_PINMUX`, and
disabling restores the prior PBR state. The SoC records the selected
edges and latches pending bits before restoring interrupts. The GPIO ISR
combines live edges with the saved bits by bank, masks disabled lines and
invokes normal callbacks. Devices have no separate resume entry point for
replay. Disabling an interrupt removes that pin from the wake mask. A
board must validate the routing and retained supplies for all wires
required during sleep.

## Wrist accelerometer

The Max+ board places a [Silan SC7A20H](../../drivers/sensor/sc7a20h.c)
on I2C2. Its bus needs LDO3 even when both panel supply switches are
off. The sensor takes its own regulator reference before probing and
releases it on probe failure. The panel can release its reference without
disabling motion detection. The sensor driver checks both identity registers before accessing
configuration.

A power-off switches LDO3 off, so after it the bus comes up together with the
driver. A restart leaves LDO3 on and can cut a read off in the middle. Two
things then stand before the first read:

- The chip needs time. The driver waits 5 ms after `regulator_enable()`. The
  data sheet gives no time. 5 ms is what Zephyr gives the LIS2DH, whose
  registers this chip has, and [some eight times what a board
  needed](../hardware/hk10promax.md#the-accelerometer-after-a-power-off). It
  is a constant of the driver because `regulator_enable()` does not wait out a
  `startup-delay-us`.
- The bus has to be freed. Its lines are low while LDO3 is off. The controller
  takes that for a bus in use and goes on so when the lines are up. Waiting
  does not help: every transfer fails until `i2c_recover_bus()`, which the
  driver calls after the wait. It takes less than 0.2 ms.

The recovery also ends a read that a restart cut off. The chip keeps its place
in the byte and may hold SDA, [also without
LDO3](../hardware/hk10promax.md#a-read-that-is-cut-off). The board gives I2C2
`scl-gpios` and `sda-gpios`, and with them the bus driver moves the lines by
hand ([patch 0082](../../zephyr/patches/zephyr/0082-drivers-i2c-sf32lb-recover-the-bus-by-GPIO.patch)):
no clock while SDA is up, else one at a time until it is, nine at most, then a
START and a STOP. The touch panel's and the charger's buses have no such pins
and keep the controller's own reset of the bus, ten clocks and no STOP.

A first read that still ends in `-EIO`, `-EBUSY` or `-ETIMEDOUT` gets one more
recovery, another 5 ms and one more read. A warning says so: an ordinary start
has none. A chip that does not acknowledge costs some 11 ms. Lines that stay
down end the start with `-EBUSY` after the first wait. A bus that hangs after
its recovery costs at most 130 ms: two waits and 60 ms for each read, which is
the bus driver's limit.
The log tells `does not answer` from `answers with ID`, which is another chip.
In JanusOS this is not on the way to the first picture, and is
[tried again](services.md#motion-sampling). JBM has no use for the sensor. It
starts the driver with the others, once, and pays this time before its menu.

Zephyr owns the bus, pin control and GPIO interrupt. One
consumer serializes configuration, fetch and channel reads. A 50 Hz request
starts the ±4 g stream and a zero rate stops it. The driver reads short FIFO
bursts and exposes the oldest remaining XYZ frame per fetch in SI units.
An empty FIFO returns `-EAGAIN` and overrun returns `-EOVERFLOW`.

One consumer owns INT1. With the stream running, selecting
`SENSOR_TRIG_MOTION` disables the FIFO and routes latched AOI2 to INT1 at
12.5 Hz. Its high-pass filter runs during streaming too, separate from
the unfiltered FIFO. The driver checks the line after enabling its edge.
A fetch while parked returns `-EACCES`. Selecting
`SENSOR_TRIG_FIFO_WATERMARK` restores fresh 50 Hz batches. After a failed
route change the consumer restarts the stream and reinstalls the trigger.
The Zephyr batch duration attribute takes kernel ticks, rounded to ms.
The driver accepts whole 20 ms samples up to 320 ms, reserving half the
FIFO for interrupt and dispatch latency.

In a test image another device can be `accel0`:
[`janus,accel-replay`](../../dts/bindings/sensor/janus,accel-replay.yaml) answers the
same calls with [recorded movement](motion-recording.md#replay). Change both when
the contract with the collector changes.

## Heart rate sensor

The [BD1688](../../drivers/sensor/bd1688.c) is on the accelerometer's bus and supply. What its
registers do is in [heart rate](heart-rate.md#the-sensor). A rate of 25 Hz begins and 0 ends, and
`SENSOR_TRIG_FIFO_WATERMARK` on `SENSOR_CHAN_GREEN` tells of each second, on the system work queue. A
fetch takes the second, or gives the error that ended it all. The caller serializes fetch and get.

### A reading every 40 ms

The chip has no FIFO and no interrupt, and of 40 ms a conversion takes 31.3. So the processor has to be
there 25 times a second, and not much later than it was meant to be. The driver has a thread for it,
`heart_light`, above the GUI, the services and the accelerometer's collector. The system work queue would not
do: whatever else runs there waits for other chips as well, a touch controller on a bus that hangs for up to
60 ms. Each time the thread

1. reads the result, two bytes in one transfer,
2. sets the light, if the next reading wants another one,
3. clears and sets the bit that begins the next conversion.

The moments come from the uptime the measurement began at, never from the end of the last transfer. A
reading has its place by the moment it was begun at. What fails or comes too late leaves
`JANUS_SENSOR_NO_READING` there and moves nothing:

| | What becomes of it |
| --- | --- |
| Up to 3 ms late, as by a transfer of the accelerometer | Begun late, and read 36 ms after that. So the next one is back in its place |
| Later | The result that waits is still good and is read. The reading that would begin now is given up |
| The result of a conversion that another one may have followed | Given up |
| A failed transfer | The reading is lost, the bus is freed, the next one is begun anew |
| A second in which the thread never ran | Not given. The uptime of the next one shows it |
| Three failures in a row | Everything off, and the error goes to the caller. Each may hold the processor for 60 ms |

A conversion counts the light in its last 28 ms. So a light that is switched as it begins is not in it, and
none of the one before is.

What a slot is late by must not go over into the next one. A conversion is begun after the transfers that come
before it, and is over for certain 36 ms later, with a clock 10 % slower than the one that was measured. So 4 of the
40 ms are for the transfers of a slot. There are three, and a fourth where the light changes, of about 0.4 ms each on the
watch, by the readings it lost before. With 1.5 ms of them 2.5 ms are left, and a slot that was 3 ms late
for another reason is followed by one in its place. Transfers would have to take three times as long to lose a reading.

Its maker lets the chip wait 7 ms longer before it counts, `0xf0` in register 0x85, and a conversion takes 38.3 ms.
Beside that the transfers had no room: each slot began later than the one before until one was given up, and an ULTRA3 lost
5 % of its readings, most of them behind the second lamp's. The counts are the same with both.

Of a chip that needs more than 40 ms every result would be the last but one, and nothing would show it. So the first
conversion has to say that it is done. If it does not the measurement ends with `-ETIME`.

### Dark whatever happens

- The second lamp is lit for one conversion a second. The thread puts it out before it reads the result. If it
  does not get there, a timer does after 42 ms, in its interrupt. While it is lit retained idle is kept out, which
  isolates the pads.
- The current in register 0x83 is 0x0f or 0. Nothing in the driver gives more.
- An end, an error and a suspend all put both lights out first. The chip is told twice, and again after 1, 5 and 30 s
  if it did not hear it. Each of its two registers ends the light alone.
- As the driver starts it puts out what a program before it may have left lit, since a restart resets the
  processor and not the chip. JBM has no use for the sensor, but a JanusOS that crashed while it measured
  starts JBM: [`bd1688_dark.c`](../../drivers/sensor/bd1688_dark.c) in place of the driver does that alone
  (`CONFIG_SENSOR_BD1688_DARK`). It writes only to a chip that says it converts.

While nothing is measured there is no timer, no transfer and no reference to the supply. The thread waits
without a limit. After a suspend whoever measured has to begin again.

### One that is not there

The driver writes 0x21 to register 0x85 and reads it back. No answer, or another one, and the device is not ready: one
line in the log and nothing else. JanusOS defers it (`zephyr,deferred-init`), as a bus that hangs keeps the
processor for some 130 ms: whoever wants it calls `device_init()` from a thread below the GUI.

On the simulator and in a test image [`janus,sim-pulse`](../../dts/bindings/sensor/janus,sim-pulse.yaml) is
[`heart0`](heart-rate.md#the-sensor). Change both when the contract with the backend changes.
