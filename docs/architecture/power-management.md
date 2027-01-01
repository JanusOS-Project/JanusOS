# Display power, shutdown and battery reporting

Three independent observations matter when measuring power. The panel can
be dark, the CPU can enter idle between events, and the board can enter
power-off. Each requires different evidence.

## Display idle

[The watch configuration](../../main/boards/hk10promax.conf) sets
`CONFIG_JANUS_SCREEN_IDLE_MS` to 10000. The [default port](../../ports/port_default.c)
checks inactivity, asks [screen](../../screen/) to blank and stops regular
FT3168 scans. The screen code coordinates outstanding transfers
and visibility of the next frame. A key press wakes the display. The waking
press is consumed so it cannot also launch a view or trigger a hold.

The 10 ms polling cap applies while the display is awake. In the dark the
GUI waits on its event semaphore. A data delivery runs a bounded slice of
callbacks without advancing visual timers or drawing. A press signals the
same semaphore, including while the previous transfer is finishing. The
watchdog continues to supervise active work. Only an intentional wait for
events marks a thread idle.

The supervisor checks the earliest active deadline with an ordinary
4 s check interval and an 8 s hardware timeout. The watch sets
`CONFIG_JANUS_WDT_IDLE_TIMEOUT_MS` to 120000. After every watched client
has waited idle for a full check interval, WDT1 gets a 120 s timeout and
the supervisor waits at most 60 s. Registering, checking in or requesting
a timed wait immediately wakes the higher-priority supervisor. It restores
the short timer before the preemptible client can continue. A new deadline
shorter than the next scan also interrupts the wait.

A quiet watch works for a moment every minute. When such an errand ends at
least a full check interval of quiet, the last client to wait idle returns
the long timeout at once, for one check interval from the start of the
errand. The supervisor then needs no wake of its own to find the watch
quiet again. Longer work waits for a full quiet interval as before, so that
an active watch does not reinstall WDT1 with every event.

This opt-in requires a watchdog that supports a bounded disable, install
and setup sequence. Only the supervisor changes the hardware once booted.
WDT1 briefly stops during each reinstall. A rejected extension latches
the ordinary schedule. Loss of protection during a change requests a
cold reboot. Idle firmware hangs can therefore take longer to recover.
The low core retains its own watchdog. Neither the recovery image nor a
board without this option changes timeout at runtime.

`CONFIG_JANUS_SCREEN_POWER_DOWN` adds device suspend to an idle blank on a
dedicated display bus. The display worker processes suspend and resume in
order. With one buffer, an alternate panel or the option disabled, the
display stays powered while blanked. Temporary blanking alone always keeps
the power rails on. With device PM the worker suspends optional inputs
listed in `zephyr,user` under `screen-inputs` even when the panel must
keep power. When eligible it then suspends the panel and its bus. It reverses
the completed steps on wake. Touch starts its own recovery work once the
shared rail is available. The GUI samples the clock and invalidates the
entire display. A failed resume leaves the panel blank and the next press retries
the unfinished step. See [display ownership](drivers.md).

A client requesting a live view or log enables a 100 ms update
deadline. With `CONFIG_JANUS_WEBLINK_IDLE_CONN`, an empty log read on
a quiet dark link backs off to one second. Incoming writes still wake
the thread immediately. Other Bluetooth work runs on writes, disconnects or provider
changes. Background work can wake the CPU while the display remains dark.
A blank panel alone gives no evidence of system suspend or retention across
deep sleep.

On the watch, `CONFIG_JANUS_WEBLINK_IDLE_ADV` requests slow connectable
advertising while the display is idle or saving is enabled. The service
subscribes to screen and profile state. The link thread applies the latest request using the GAP slow
interval or fast interval 1. An existing connection takes precedence.
After disconnect, the thread waits for the connection object to be
recycled before restarting advertising. Discovery in the dark can take
longer. JBM keeps its fast advertising interval.

### What counts as use

The time to the automatic dark runs from the last use (`wm_display_used()`): a wake, a
key, the crown, a touch, or a panel of the system's that has just come or gone. LVGL's own
inactivity is not asked. It takes a contact for use as long as it is there, and a contact
that [only lies on the glass](graphics.md#contacts-at-rest) once kept a sleeping user's
screen lit for 18 minutes. Such a contact does not cancel a wrist dismissal either.

What is looked at for minutes without a touch, such as a [breathing](breathing.md) session, is not
used but watched. The destination in front says so with `wm_display_watch()`, and ends it at the
latest as it leaves. It holds back the time-out alone, and not even that with a critical battery. An
arm that goes down darkens the screen as ever, and nothing is lit for it. With the end of it the time
starts again, without that counting as use. Three things keep a screen lit, then, and each is for
another case:

| Mechanism | Time-out | Wrist | For |
| --- | --- | --- | --- |
| `wm_display_used()` | Starts again | An arm that went down before no longer darkens it | A touch, a key, the crown |
| `wm_display_watch()` | Held back | Darkens | Something watched |
| A layer's `keep_visible` | Held back | Darkens nothing | Something that must be seen until it is answered |

## Ownership at the sleep boundary

The board policy in `ports/hk10promax/power.c` selects Zephyr states and
orders notifiers. Its private `pm/` modules own wake routing, controller
bootstrap, PSRAM checks and optional register snapshots. The common
port requests performance states through Zephyr CPUFreq.
The SoC owns interrupt masking, the SRAM stack, oscillator and memory
handoffs. It rechecks the LCPU handshake and the saved IRQ enable masks
against pending bits after the cache clean. A declined handoff leaves the
IRQ pending for its owner. A failed PSRAM probe inhibits retained idle for
the rest of that boot.

`CONFIG_SF32LB52X_PM_STAMP` optionally reserves the last cache line in
PM SRAM. On the watch, the 16 KiB window starts at `0x20061000`, just
above the 68 KiB log. The boot loader reloads code at `0x20020000`
before JBM runs. Keeping the note outside that image lets it survive
a warm restart. A valid nonzero stage at initialization identifies the
last incomplete operation and inhibits retention for that boot. The stages
in order are handoff, memory entry, clock park, wait, supply restoration,
crystal, DLL1, DLL2, clock restoration, memory exit, optional image
readback and kernel return. Readback uses stage 12 to preserve the
existing kernel return value of 11.
Zero means completed or unknown. A cold reset, a loader or another image
can overwrite this SRAM. Preserve host logs separately. The diagnostic
does not access RTC backup registers or persistent storage.

## Low-power timekeeping

On HK10 Pro Max and Pro Max+, the [board port](../../ports/hk10promax/)
provides the custom Zephyr PM policy. Once the display goes dark, an
unlocked runtime idle state with enough time for its minimum residency
and exit latency can stop SysTick. The [overlay](../../main/boards/hk10promax.overlay)
assigns LPTIM1 to the SoC as a one-shot companion. At boot, two bounded
one-shots check expiry and restart. Before each wait the SoC checks
for an advancing count consistent with the new shot and the free-running
clock. An interrupt cuts this check short. The check has a ten-edge bound
and an independent poll limit in case the oscillator stops. A failed
arm skips WFI and returns to normal kernel timekeeping. The driver avoids
the separate counter reset bit, which can remain set across a warm boot.
It reserves four low-speed edges for startup and one for phase.
HPSYS AON GTIMER measures the actual elapsed interval, including interrupted
waits. The clock hook takes an unsigned counter difference and carries
fractional microseconds into the next conversion. It caps each interval
at one minute to keep the subtraction unambiguous.

The board configuration selects LRC10. That selection alone cannot establish
which components are populated. The SoC checks the RTC clock selector and
measures GTIMER against active uptime while the display is on. A complete
calibration requires at least one second. After a shorter glance, the
previous calibration can survive only with the same clock source and a
live measurement of at least 100 ms within 2% of that rate. A missing,
inconsistent or out-of-range measurement leaves SysTick running. A failed
one-shot arm defers the next attempt by at least 100 ms. The next
ordinary idle opportunity can retry without a separate timer. Neither
path resets the shared counter or rewrites RTC backup registers.

The port also passes a validated LRC10 measurement to the Zephyr RTC
calibration API when the display goes dark. It derives the correction
from the measured input and the nominal RTC frequency. There is no
second sampling window or periodic calibration wake. The crystal path
skips this correction. A failure leaves the wake timer independent of
calendar accuracy.

The PMU, too, counts with the LRC10 here, and with it how long the 48 MHz
crystal settles before it is said to be ready. While the main core sleeps
deeply nobody else keeps the crystal running, and the radio core waits that
long at each event of a connection. The number is in a PMUC register that
keeps an earlier firmware's value until the power is gone. SiFli's 63 cycles
are 2 ms of the 32 kHz clock of its firmware and more than 6 ms of the LRC10,
later than the event. Every connection then ended 4 s after the screen went
dark, on a watch that had run the vendor's firmware and not on a board that
had been without power. The clock driver writes 20 cycles, 2 ms
([patch 0083](../../zephyr/patches/zephyr/0083-drivers-clock_control-sf32lb_rcc-time-the-crystal-by-the-clock.patch)).
On a board links were held with 1 to 31 cycles, 31 being the value after a loss
of power, and lost with 40, 48, 56 and 63, whatever else of the PMU's setup was
the vendor's.
On a board without a display the port never allows deep sleep, so
this cannot be seen there without a change to it.

When the RTC restores a fraction of a second, its calendar can advance
before the ten-bit fraction reaches zero. During initialization and
while the shift is pending, the driver returns `-EBUSY` so the [time
service](services.md#calendar-updates) can retry. After the shift
takes effect, the SF32LB driver normalizes
that remainder and borrows one second from the calendar, including
across midnight. A second divider change during the correction keeps what
is left of it.

The Zephyr GPIO driver takes `GPIO_INT_WAKEUP` from each interrupt's
devicetree flags. Starting or disabling an edge updates that pin's AON
route. For PA24 through PA27, which share the RTC PBR0..PBR3 pads, arming
a retained wake edge also enables the matching `RTC->PBRnR` input path
(clearing OE, setting IE, and mirroring PE/PS from `HPSYS_PINMUX`) so edges
still reach the AON detector while HPSYS pads are isolated in deep sleep;
disarming restores the prior PBR bits. The SoC snapshots the pin latches
and pends the GPIO interrupt, where live and retained bits are combined.
This preserves the usual callback context for touch, charging and motion.

PA26 and PA34 can wake the Plus through either the live GPIO controller
or the AON latch. Runtime idle can end on the GPIO interrupt alone. A
local GPIO callback checks the logical level and signals the GUI directly
on a press while dark. A released level cannot initiate a live wake.
A retained pulse may finish before the GPIO can be sampled. A work item
delivers that latch after time compensation. Pending keys prevent
re-entry. The port consumes a matching debounced report for two debounce
intervals, or for as long as the original wake press is still held.
Ordinary timer and radio interrupts leave the display dark.
On the Plus, PA38 is the accelerometer interrupt. A motion interrupt
alone cannot turn on the panel. The wrist detector makes that decision.

The SoC preserves an interrupt return after timer expiry or pin wake.
This lets the scheduler run threads made ready by time compensation
before the idle loop chooses another deadline.

## Retained idle

The Max+ keeps LDO3 on for motion sensing. Panel suspend drives the
panel supply switches low and drops only the display regulator reference.
Removing the remaining supply makes both I2C2 lines read low, even
with the HCPU at its normal rate.

The watch maps Zephyr suspend-to-idle to SF32LB52x Deep Sleep. The SoC
implementation is selected by `CONFIG_SF32LB52X_DEEP_SLEEP`. A connection
initially prevents retained idle. When traffic stops with the display off,
the worker requests a 60 to 90 ms interval with peripheral latency four.
Traffic requests 7.5 to 15 ms and zero latency. The reported interval in
the Bluetooth log uses units of 1.25 ms. Starting a request revokes the
previous permission to sleep. An asynchronous rejection from the current
peer also invalidates any older decision in the worker. The diagnostic
rejection count includes local submission failures and negative peer
responses. A delayed callback from a previous peer has no effect.

The [link](../../link/Kconfig) selects
`CONFIG_BT_PERIPHERAL_PREFER_L2CAP_CPUP`, for JanusOS and JBM alike. The
watch's link answered valid Link Layer requests with invalid LL parameters
(0x1e) but accepted the interval over L2CAP. And a Link Layer request is a
command that the host waits for in the thread that takes incoming data,
where an install [ends with it](threading.md#commands-to-the-bluetooth-controller).
Zephyr still validates the parameters and delivers the actual result
to the link worker. The preference applies only to locally requested
peripheral updates.

With `CONFIG_JANUS_WEBLINK_RETAINED_CONN` the worker can release the
connection lock after a confirmed interval of at least 60 ms with valid
latency and supervision timeout. A pending request, rejected update,
subscribed view, busy receiver, queued write or change of peer prevents
that release. New input reclaims the lock in the receive callback. The
worker cannot undo this with an older snapshot. With this option disabled
the constraint lasts until disconnect.

A client that remembers the slow parameters, as Linux does, may connect with
them. Zephyr holds a request of the first five seconds back and reports
nothing if it finds nothing to change then. The worker therefore counts
parameters that are in force already as confirmed.

With `CONFIG_JANUS_COMPANION` the same rules hold for a phone. A write to its
service counts as traffic, and so does a packet to it while the connection is fast.
A packet to it on a slow connection goes out as it is. One that is not out yet
prevents the release, and a pairing counts as traffic from its request to its end.

The host retains separate device constraints through command completion,
deferred receive and outstanding ACL data. The mailbox driver checks its
local queues, partial packets and both transfer directions before
dropping its constraint. The SoC rechecks requests and pending interrupts
at the final handoff. Any of these can veto retention independently.
Starting advertising also holds
the lock until the controller replies to all setup commands. The display
and its controller must both be suspended, with no device busy or power
state constraint active.
The pads are isolated in retained idle, and nothing says that the
vibration motor's pin keeps its level meanwhile. So its driver holds
the constraint of its devicetree node from the start of a pulse to its
stop. Between the pulses of a rhythm the watch may sleep as deeply as
the time allows.
I2C transactions and ADC conversions hold their devicetree constraints
until completion. Their deadlines also rule out reprogramming the
low-power timer for individual byte interrupts. A rejected deep interval
can still use runtime idle when those constraints allow it.

On Max+, touch wake defaults to off. QEMU has it on, with the touches of
[its screen](../../ports/mps2/screen.c). Enable `CONFIG_JANUS_TOUCH_WAKE`
to keep the FT3168 in automatic
monitor mode. PA30 stays high while PA01 is off and PA00 holds the
panel in reset. A falling edge on PA43, via GPIO or AON, queues one
wake key. The first contact is consumed until release. The dedicated
I2C bus can suspend without periodic reads. With touch wake disabled,
the worker holds the controller in reset and releases the bus pins.
Resume restores pin control and the bus before regular reads.
A busy bus rejects suspend. The independent PA27 charger wake edge feeds
the same debounce work as the live GPIO interrupt.

Only rotation contacts PA32 and PA33 park when the display sleeps.
PA26 and PA34 stay available as physical keys. Their [input device](drivers.md#rotation-and-buttons)
keeps its runtime reference across every display transition. PA38 can wake the
processor for motion without turning on the panel. The debug UART
releases its clock and pads between polled writes. Direct UART clients
must acquire a runtime PM reference on this port. The JBM console and
RAM loader use their own board configuration.

The gauge holds one Zephyr runtime PM reference across a reading.
The composite driver keeps its primary sensor available. The voltage
divider holds the ADC until sampling ends. Between reads the ADC can
disconnect the battery monitor and turn off its reference LDO. The
shared bandgap stays powered. The driver restores the reference, settles
the converter and preserves the slot configuration. RF calibration keeps
a separate reference until the ADC is returned. This path requires a
synchronous ADC. Check the analog enable bits and compare raw samples
with a stable supply before assessing voltage trends.

An LCPU request can outlive the previous firmware in the always-on
domain. The reset path retires that request only with the LCPU held in
reset. Either direction of outstanding inter-core traffic vetoes deep
sleep while the cores are running.

After cleaning the data cache the HCPU switches to a private stack in
internal SRAM. It saves and restores the NVIC enable masks on that
stack, so the interrupt snapshot survives external memory half sleep.
A pending interrupt cancels the transition without losing its enable bit.
AON pin, LPTIM1 and LCPU requests remain wake sources. The SoC switches
to HRC48 and stops the two DLLs. Both MPI selectors park on source zero
before their clock stops. Both enabled DLLs must lock before restoring the original
selectors. The CPU restores pad isolation, the original clocks, external
memory and interrupts before returning to the kernel. A failed clock or
memory restore requests a reset from internal SRAM. Returning to a stack
in uncertain memory could corrupt kernel state.

`CONFIG_SF32LB52X_RETAIN_D1` is an opt-in supply transition for retained
waits on revision 3. Leave it off until ordinary sleep, both MPI clocks
and the factory steps have been verified on the board. The RCC driver
extracts S0 and S1 during the existing trim read. A missing step, another
revision or conflicting S1 readback prevents this optional step. The
internal SRAM path can select D1 after both DLLs stop. It restores S1
and allows at least 250 microseconds for the supply to settle before
restoring memory timing and high speed clocks. No NAND command is issued.
The `d1` counter counts completed waits with a confirmed D1 selector.
The `d0` counter counts a measured interval only when the full D0 clock
and supply point matches on both sides of the handoff and no D1 switch
occurred. Comparing frequency alone would miss a selector mismatch.
It does not measure analog voltage or energy.

Read `deep_us` and `deep_n` as time and entries at the wait instruction
in the deep path. LPTIM1 retains the count at one-shot expiry and at
early wake. GTIMER can briefly show the old sample on return from WFI.
It supplies total elapsed time after clock recovery. The board reserves
12 ms for exit, including clock restart and memory recovery.
The wait measurements exclude preparation and recovery and cannot prove
the electrical state of a rail.

With `CONFIG_SF32LB52X_PM_VERIFY_IMAGE`, the SoC invalidates one data
cache line of the sleep routine's load image before the handoff. After
the memory controller resumes, the first explicit image read compares
those 32 bytes with the retained copy. Both the comparison and its stack
remain in internal SRAM. Failure to prepare the cache vetoes entry. A
mismatch requests reset from SRAM because even the normal code or stack
may be unreadable. This diagnostic is independent of the stage marker.

Statistics builds also reserve 512 bytes across initialized (128 bytes),
zero-initialized (256 bytes) and uninitialized (128 bytes) data in PSRAM.
These private buffers own whole cache lines and carry a new pattern on
each attempt. `verified` counts waits with all three samples intact after
return to the kernel. A failed data check increments `corrupt` and blocks
further deep waits. A reset before kernel return cannot update either
counter. `fallback` counts accepted requests that did not spend a measurable
interval there. These checks sample a small fraction of PSRAM.

## Choosing a sleep interval

The [power layer](../../power/) contains portable latency budgets and
idle arithmetic. Individual operations use Zephyr PM latency requests
in their existing backends. Zephyr aggregates concurrent requests and
the idle policy calls `pm_policy_state_is_available()` so both latency and
device locks apply. No service owns the CPU clock.

| Operation | Maximum added wake latency | Lifetime |
| --- | --- | --- |
| Display with fixed foreground rate | 500 µs | Before resume through the last visible frame |
| Panel with power on a dark screen | 500 µs | A turn of the wrist, until it is over or the screen is lit |
| Storage | 500 µs | A settings load, save or delete |
| Transfer | 500 µs | Received data, transfer or a live remote view |
| Bluetooth | 2 ms | Advertising setup and the active connection window |
| Battery | 2 ms | Gauge resume through the last conversion and release |
| Motion | 4 ms | Draining the FIFO, excluding the wait for new samples |

The budgets are policy inputs. They do not predict time from a button
press to panel illumination. A motion batch alone permits a reduced CPU
rate. The synchronous battery read requests the active rate only while it
owns the gauge, including provider startup. No request persists between
readings or on an error. I²C and NAND independently hold the device constraints
declared in devicetree during a transaction.

With `CONFIG_JANUS_CPU_FREQ`, Zephyr latency notifications at 2 ms or
less request the active P-state before the requesting thread continues.
Relaxation only allows a later downshift. The port calls
`port_cpu_idle()` once the panel, its bus and other devices are safe.
A connection lock on retained idle alone does not prevent a downshift.
This works even when retained sleep is compiled out. That build reports
clock residency with zero retained supply trim and step fields.
An active bus defers the change until a later demand or measurement.
A clock error triggers a nominal request and prevents further downshifts
until restart.

### Load and interaction

With `CONFIG_JANUS_CPU_GOVERNOR`, the display no longer holds a latency
request throughout its visible lifetime. The port calls
`port_cpu_screen(true)` before resume and `port_cpu_screen(false)` after the
last frame. A visible screen still excludes board sleep. Input, a busy
animation and resume request the first enabled point immediately. Each
request renews a 300 ms hold. A late periodic redraw alone contributes
to the load window without renewing the hold. Independent hard deadlines
keep priority.

The port reads Zephyr's idle-hook load in per mille every 100 ms while
interactive. It resets the measurement at every frequency boundary. A
window above 80% moves up one point. Three consecutive windows below 30%
move down one point. Either boundary breaks the downward sequence. An
invalid sample requests the first point. The two thresholds, period,
hold and number of windows are configurable in [ports](../../ports/Kconfig).
The governor owns the resettable load counter. Do not enable periodic
CPU load logging or reset it from another consumer. Blanking stops the
meter and clears the hold. A safe idle opportunity can select the last
point directly without a periodic wake.

The fixed HK10 policy asks for 240 MHz and 48 MHz through the active and idle
aliases. With clock-only scaling both use the normal supply and boot MPI
parents. With `CONFIG_SF32LB52X_DVFS` the Max+ and the ULTRA3 can use all four calibrated
points. The setter checks the live RCC rate and the kernel cycle rate.
The table lists nominal frequencies in MHz. The two eFuse trim codes are
specific to each chip. The rail columns describe programming codes.

| Point | HCPU | PCLK1 | MPI parent | PSRAM | Buck | HCPU LDO |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| S1 | 240 | 120 | 288 | 144 | 15 | S1 trim |
| S0 | 144 | 72 | 240 | 120 | 13 | S0 trim |
| D1 | 48 | 48 | 48 | 24 | 10 | S0 trim minus 3 |
| D0 | 24 | 24 | 48 | 24 | 9 | S0 trim minus 5 |

A D state applies during execution and can persist across a sleep.
The optional D1 step for a retained wait entered from S1 is independent
of that choice. A temporary sleep step never replaces the selected run
state. See [the frequency handoff](drivers.md#changing-the-hcpu-rate) for
supply ordering, clock ownership and memory recovery. The residency
estimate uses `CONFIG_JANUS_IDLE_POLICY` independently.

The SoC captures transient LCPU wake flags on return from WFI and again
before restoring the wake mask. It combines these samples with the final
wake status. A wait shorter than one timer tick gets zero retained time
and prevents a second WFI on the same handoff. Before choosing a state
the port checks the current source against the measured wake clock.
The SRAM path repeats the hardware checks after interrupts are masked.

[The board policy](../../ports/hk10promax/pm/idle.c) receives the earliest
Zephyr timeout or policy event. It checks the live wake clock, key route,
device PM state and aggregate latency. The port estimates transition time
from the difference between the whole interval and time in WFI. The SoC
returns after a declined handoff without waiting. It reports preparation
and wait separately. Only successful
retained waits update the time estimate. Each new observation gets one
eighth of the weight after the initial sample. The minimum is the larger of
the devicetree floor and the estimate times `CONFIG_JANUS_IDLE_COST_RATIO`.
At the default of 16, a measured 9 ms costs 144 ms of required residency.
A failed or very short wait doubles that minimum up to three times.
Successful longer waits remove one step at a time. The board caps the
result at 500 ms and adds the exit allowance separately. This limits time
spent switching states. Energy break-even depends on board current.

The [forecast](../../power/include/power/forecast.h) learns recurring pin
and radio interrupts independently. The port uses the last selection time
plus the measured interval because exit notifications normally precede
system timer compensation. Three consistent intervals from 8 ms to 2 s
are required. Reserve two milliseconds plus one eighth of a period for
jitter. Ignore stale patterns, a change of pin and a deadline more than
three periods away. A producer that parks after its last batch therefore
cannot veto an entire long wait. Interactive use clears the history.

This prediction may defer a downshift or select timer idle. A forecast
never requests an earlier wake and
an isolated interrupt cannot establish a pattern. A build with
`CONFIG_JANUS_IDLE_POLICY=n` uses the devicetree minimum while retaining
the same safety checks. Compare the two with the same build options,
input sequence, power source and radio activity.

Zephyr deadlines set the alarm, with one exception. When nothing but the
low core stands in the way of a retained wait, no interrupt tells the port
that it is done. That usually takes some milliseconds, while the deadline
can be a minute away. The port then
[looks again](../../power/include/power/idle.h) after a timer idle of
10 ms. A wait that lasts that long doubles the next one, up to one second,
until a retained wait succeeds. Other wakes on the way do not count, so that
the last wait is never longer than the low core was busy. A handoff that the
SoC declined is followed by such a wait too, so that the port does not
attempt it in a loop. The power diary names these wakes after the radio's
core, or `timer` if something else declined the handoff.

`power policy` counts the decisive reason on each dark policy call.
`predicted` counts all shortened estimates and `forecast` only the ones
that changed a retained choice. `clock` includes the unarmed timer retry
window. `limit_us`, `budget_us`, `min_us` and `penalty` describe the last
decision. `last_us` describes the last completed wait. The counters
`handoff_us`, `rejected_us` and `retained_us` separately sum successful
transition time, rejected transition time and retained WFI time. The
last overlaps the ordinary deep total. `short` counts completed retained
waits below the selected minimum. Zephyr may skip the policy entirely
when all states are locked. These counts cannot describe those intervals.

Statistics report the last measured HCPU rate in `hz` (zero before the
first switch), successful `changes` and `clock_errors`. The `overhead_us`
estimate and `peak_us` maximum cover transitions. Event history records
rate changes to correlate them with key delivery and the visible frame.

The clock totals include time spent asleep while each run state was
selected. They overlap CPU sleep totals. A zero D1 step means the startup
preflight could not qualify this supply. The SoC repeats the preflight
before each attempted D1 wait.

## Adding a CPU frequency port

1. Supply the Zephyr `cpu_freq_pstate_set()` implementation through the
   SoC. Keep voltage, flash timing, oscillator handshakes and the kernel
   clock synchronized there. Use the native clock control driver for the
   actual switch. Require a bounded synchronous setter that can run under
   Zephyr's latency subscription lock.
2. Declare the supported `performance-states` in devicetree. Set the
   `cpu-active` and `cpu-idle` aliases. The common code uses neither
   numerical identifiers nor a specific clock source. For adaptive scaling,
   put the active point first and list enabled states in decreasing order
   of performance. Select the idle-hook load backend on a single CPU.
3. Select `CONFIG_CPU_FREQ_POLICY_MANUAL` and `CONFIG_JANUS_CPU_FREQ`.
   Manual mode has no polling timer. It rejects configurations requiring
   a periodic thermal cap. A platform with an asynchronous setter or a
   different governor can retain its existing frequency policy.
4. Define idle states and device constraints in devicetree. Call the
   common idle hook from the board policy after confirming that device
   clocks can change. Ports without CPUFreq can use the same latency
   requests and Zephyr idle constraints.
5. Run `tests/power_policy` for concurrent requests, deferred downshift
   and failed transitions. Verify clock readback, peripheral timing and
   wake latency on the new target separately.

## User preferences and temporary limits

The system publishes the effective `power/profile` separately from
`settings/display`. With power saving enabled the timeout is at most
five seconds, brightness is capped at 25 percent, wrist gestures are
disabled and discovery is slow. Step detection and active Bluetooth
traffic retain their normal behavior. Manual exit or connecting external
power restores the latest preferences. Charging may have stopped while
the cable is still attached.

The watch warns at 20 percent and again at 5 percent. The Kconfig
limits are exclusive. User timeout values are seconds up to 3600. A zero
value uses the port timeout. A port without inactivity handling remains
interactive.

On the power menu tap the battery percentage to confirm entering or
leaving Low Power Mode. Low battery also offers saving once. The critical
notice asks for a charge and has no automatic shutdown or saver action.
Both wait for an interactive display. The battery service applies the same
hysteresis to the retained level and the alert events, including the first
reading.

## Shutdown

While awake, holding the lower button begins preparation at 1.5 seconds
and shows the power menu at 3 seconds while held. Releasing early cancels
the pending action. Confirming shutdown takes the power-off path where
`CONFIG_POWEROFF` is enabled. Inspect [JBM wake handling](../../jbm/start/wake.c)
when investigating the next startup. This path re-enters boot selection.

## Measuring the watch

The [power service](../../services/power/) publishes battery and charger
state. The charging indicator requires an active charging status. When neither
charger status nor battery current is available, `DC_CHARGE_UNKNOWN` keeps
the voltage estimate usable in either direction without generating plug or
unplug events. A current setting alone cannot establish charging or board draw.
Check for a bench supply configuration and record whether charging is active.
Report the power source, initial state, display state, elapsed time and
measurement method. For short intervals use current measurements. Smoothed
battery percentages hide short peaks and small changes.

Test inactivity and wake dispatch separately from shutdown. Confirm that
the first visible frame is current, the waking press is consumed and the
next press works. Use device measurements for energy claims.

## Wrist gestures and inactivity

On a motion-enabled watch, the GUI subscribes to `health/raise` on its own
executor. It checks the screen state, event age and raise-to-wake setting
before using the same panel and touch restoration path as a button. A
physical press has priority. A raise carries no key action and cannot
extend the timeout of a display that is already on. The [motion collector](services.md#motion-sampling) may park while
blank if its interrupt line remains available to wake the processor.

Window management can ask for light too, with `wm_display_light()`, when the
user has to see something now: a phone that wants to be paired with, or that
looks for the watch. That is neither a gesture nor a press. It does not
depend on the raise-to-wake setting or the profile, and the power monitor
counts it as a wake of another source.

On a lit display, 200 ms clearly away from all [reading positions](services.md#a-lowering)
after a raise or a confirmed view produces `health/lower`. The [window manager](../../wm/display/) passes
the pending gesture, inactivity time and current layer protection to
[the display rules](../../power/include/power/display.h). A touch in use,
a held key or an interaction since the arm went down cancels blanking. The
wake is no interaction: an arm may be down before the display is lit. A hand
that is [put back](services.md#a-hand-put-back) may leave the dial in view, so
that blanks the display only if there was no interaction since the wake. The
port checks input again when closing the gate. The display stays lit for 150 ms
at least: the port needs 100 ms of that to [check the clock](#low-power-timekeeping)
of its deep sleep. A modal or launcher animation prevents a
wrist dismissal. A foreground layer with `keep_visible` also blocks
the ordinary timeout until the layer is covered or removed. Something
[watched](#what-counts-as-use) blocks the timeout alone. A rejected
gesture is consumed. A reversal before delivery cancels that specific
lowering event.

### Power before the light

A panel without power takes about 0.1 s to get ready, and its first frame is drawn after that.
A wrist takes longer than that to turn. So the health service tells of the turn before it is
sure of a raise: `health/turn` says that one has begun on a dark display, and a second event,
with `over`, that it came to nothing. Between the two the display rules answer
`DISPLAY_PREPARE`, and the port powers the panel, its controller and the touch panel, all
of them dark. A raise then finds them ready.

```mermaid
stateDiagram-v2
    Off: Dark, no power
    Ready: Dark, powered
    Off --> Ready: turn
    Ready --> Off: turn over, or 1.5 s
    Ready --> Lit: raise, press
    Off --> Lit: raise, press
    Lit --> Off: timeout, lowered
```

[`power/panel.h`](../../power/include/power/panel.h) has these transitions, without the hardware.
The devices take their time, and nothing interrupts them: a turn that is over before they are
ready takes their power away once they are. If they fail during a turn they are left alone until
the next one, and a raise or a press tries them again.

A powered panel is all that differs from any other dark time. The processor keeps the display's
latency, and retained sleep waits until the panel has lost its power, as it always does. The rate
of the low-speed clock is measured on a lit screen alone, so a turn neither measures it nor loses
it.

The turn is no gesture. It lights nothing, `system/screen` stays off, and touches are ignored as on
any dark screen. It is subject to the raise-to-wake setting and the battery saver as a raise is. The
health service ends every turn within a second of sampled time. For a sensor that fails meanwhile,
window management has a limit of its own of 1.5 s.

Each turn that comes to nothing costs the power of a dark panel for as long as it lasts. How often
that happens is a property of the [detector](services.md#wrist-gestures), and part of what it is
judged by.

The watch step table `early_light` ([testing](../development/testing.md#step-tables-on-the-watch))
publishes a hundred turns that come to nothing, one that is never ended, and raises with a turn 0.3 s
before them and without one. It checks the panel's power after each and notes the time from
each raise to its first frame.

## Optional measurements

For initial board investigation, enable `CONFIG_JANUS_STANDBY_AUDIT` with
power statistics. The first active, blank, selected sleep, retained exit
and restored frame are phases 0 through 4. The port records the supply
and clock registers, inter-core request state, pad bias, output enables,
RTC PBR0..3, AON wake-mode (CR1/CR2) and GPIO1 ISR0 registers.
An entry snapshot precedes the SoC sleep checks. Only a retained exit
proves the processor reached deep sleep. Formatting runs in thread context.

The board selects the RC wake advance in the controller startup hook.
The Zephyr SoC function `sf32lb52x_lcpu_sleep_prepare()` owns access to
the revision 3 controller's 512-byte, non-cacheable boot table. The
standard Bluetooth host API cannot supply these values before controller
ROM initialization. This is the only hook needed by the board.
The SoC first checks the silicon revision, memory size, HCPU wake request
and active low-power domain. Only then may it read the remote CPUWAIT bit.
Without a halted controller it cannot even inspect the table. It validates
the header, writer flag, lengths and duplicate sleep fields. A missing
tag is reported as -1. An advance of zero requests inspection only.

With `CONFIG_JANUS_CONTROLLER_SLEEP`, an RC-clock board can append a
missing wake advance of 4500 microseconds. The independent
`CONFIG_JANUS_CONTROLLER_EXTENDED` option also requests extended sleep.
Both default off. A conflicting value, malformed table or lack of room
rejects the entire addition. Other fields remain intact. Only the RAM
copy changes. The SoC publishes the new length after all tag bytes are
visible. A successful readback describes the input to controller boot.
The controller may still choose a shorter interval. When comparing boots,
check the initial values in the audit log. A previously populated RAM
table may already satisfy the request.

The radio counters
count handoffs, LP active observations, HCPU requests, LCPU requests
and LCPU wake indications, in that order. These observations coincide
with HCPU wakeups and cannot establish radio duty cycle.

Both monitor options default to off. Set them on the JanusOS application,
independently of the bench supply option. Use a separate build directory
for each profile. Leave the full shell disabled to use the read-only
diagnostics over the existing development command transport.

| Option | Recorded information |
| --- | --- |
| `CONFIG_JANUS_POWER_STATS` | Cumulative CPU intervals, counts and pending exception numbers |
| `CONFIG_JANUS_POWER_TRACE` | Separate circular histories of transitions and battery samples |

Either option enables the summary. The recorder runs on a single CPU. It
does not schedule work, sample the gauge independently or log from idle.
The Cortex-M idle probes forward idle entry and exit to the Zephyr
CPU load backend when both are enabled. A system tracer takes precedence.
Check `CONFIG_JANUS_POWER_IDLE_HOOKS` before interpreting
a zero idle count. The probes measure the architecture idle path around the
wait instruction. A pending exception is the highest priority one observed
on return. It may have been pending before the wait. Vector zero means unknown.

Use these commands in a connected development session. Disconnect before
measuring untethered standby. Reading the report also wakes the radio.

| Command | Response |
| --- | --- |
| `power` | Session, reset flags and validity, uptime, display state, cumulative times and counters, last reading and history sequence limits |
| `power clocks` | Rate, ms in nominal and background states, aggregate latency and changes, trim codes, qualified D1 step and enable flag |
| `power rates` | Last load in per mille, active samples and boosted samples modulo 2³², then milliseconds per observed rate in Hz. Overflow marks more than eight distinct rates. |
| `power link` | Confirmed interval in microseconds, latency, timeout in 10 ms units, requests, grants, GATT acceptance and connected wait times |
| `power motion` | Daily steps, FIFO frames, interrupt and timeout reads, batch duration, errors and autonomous motion wait time |
| `power radio` | Controller revision, clock, RAM table validity, profile readback and both sleep fields |
| `power handoff` | Rejected handoffs by precondition, radio, pending IRQ, cache clean and short or aborted SRAM wait |
| `power supervisor` | Supervisor checks, early signals, longest gap, long and short reinstalls, rejections and selected timeout in ms |
| `power policy` | Dark policy decisions, estimated windows, actual waits and separate handoff costs |
| `power schedule` | RTC minute work, early reads and failures, battery deadlines, shared minutes and charger notifications |
| `power vectors` | Nonzero exception counts as vector number and count |
| `power events 0` | Rows of sequence, uptime in ms, event, value |
| `power samples 0` | Rows of sequence, uptime in ms, mV, raw and smoothed percent, charge state, quality bits, cumulative dark ms, display wakes, idle microseconds and count, deep sleep microseconds and count |

The last two requests take an absolute decimal sequence number. Page through
complete rows by requesting the last returned sequence plus one. Stop at
the exclusive limit from the summary. If a sequence has expired, start at
the current limit less the configured ring capacity and report the gap.
The defaults retain 1024 readings and 128 events in RAM. Reset clears both.

For multi-day testing, add `-DEXTRA_CONF_FILE=$PWD/main/standby.conf`
to the watch build after `--`. This profile retains 4096 battery rows
with a 900 second minimum interval. It leaves gauge scheduling and live
readings unchanged. The first read and changes in charge state, charger
presence or quality bypass the interval. At one read per minute, 30 days
of stable readings occupy 2881 rows including the start. Frequent state
changes can still evict earlier readings. The default interval is zero.

Start on a full battery. Save a summary and confirm the input validity
and unplug event. Disconnect for the untethered run. Record the host
time and avoid periodic Bluetooth queries. Save the final summary and
histories before restarting. Check elapsed time against the host,
separate any charging or display activity and reject gaps, resets or
memory errors. Measure a connected client in a separate session.

Treat changes of log session as separate runs. Reset flags describe the
value available to this image at startup. Earlier boot stages may have
cleared the hardware cause.

A dark interval starts after successful blanking and ends after the first
completed frame and successful display enable. The first accepted wake
request starts the existing latency measurement. The five blocked
counters track blank failure, reveal failure, busy devices, pending
events and insufficient time in order. The current idle path only
reports states it actually enters.

### Wake timing

Event timestamps use the same wrapping 32-bit uptime in milliseconds.
Source 1 is the crown button, 2 the lower button, 3 touch and 4 the
wrist. With `CONFIG_JANUS_POWER_TRACE`, inspect the following records.

| Record | Observation | Value |
| --- | --- | --- |
| `edge` | Asserted button press in GPIO callback while waiting in the dark | Button source |
| `press`, `release` | Debounced button delivery through Zephyr input | Button source |
| `motion` | Autonomous motion notification at the sensor callback | Wrist source |
| `raise`, `lower` | Health service about to publish a gesture | Estimated timestamp of the decisive sample |
| `cancel` | Health service withdrawing a lower request | Timestamp of that request's decisive sample |
| `key` | First request after blanking | Accepted source |
| `visible` | First interactive frame completed and display enabled | Milliseconds since `key`, zero without a known source |

The watch records the existing callbacks when tracing is enabled.
An `edge` record requires an asserted button level while dark-idle, so a
release or pad-isolation glitch is ignored; contact bounce while pressed
can still repeat it. An accepted wake may precede the debounced press. A tap entirely between
debounce samples can leave no press or release report. Use the first
matching observation for an accepted key. The callbacks do not change
interrupt configuration. A motion trigger can restart sampling without
a raise. While already walking,
a raise need not follow a new trigger. Gesture dispatch can be cancelled
or ignored. Only a completed reveal counts as a display wake.

Measure the gap from dispatch to GUI acceptance separately from
`key` to `visible`. A sample time is reconstructed from a FIFO batch
and can differ from callback uptime. These intervals exclude physical
switch closure before interrupt delivery and optical panel response.
A missing or overwritten observation is an unknown interval.

With statistics enabled, `rate_mHz` reports measured millihertz and
`lxt` records the RTC clock selector at entry. Interpret them only after a
successful interval. `expired` and `early` count waits with and without the
timer overflow flag. `pins` gives crown and lower AON counts. Multiple
sources can coincide. `longest_us` covers the longest recorded wait.
AON latency starts at key delivery after kernel time has been restored.

Quality bit 0 indicates a valid gauge reading, bit 1 a known charger state,
bit 2 a known external supply status and bit 3 an attached supply. A fallback
estimate can show zero charge even when the charger is unavailable. Require
a valid input status or independently verify the supply before interpreting
the sample as battery-only. Compare differences of cumulative counters over
the same elapsed interval. Uptime fields use unsigned 32-bit milliseconds.
