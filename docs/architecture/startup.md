# From reset to the first frame

On a watch, [JBM](boot-manager.md) transfers control to the selected image.
A simulator can enter [main](../../main/main.c) directly. The order below
matters because a service can publish as soon as its start function runs.

```mermaid
sequenceDiagram
    participant M as Main
    participant S as Services
    participant B as Boot thread
    participant G as GUI thread
    M->>M: Start watchdog, log and OSAL
    M->>M: Register the catalog, assemble topics, initialize data center and port
    M->>S: Start storage, queues and services
    M->>B: Create boot thread
    B->>B: Initialize runtime and confirmation
    B->>S: Wait for settings within the boot budget
    S-->>B: Loaded values or defaults
    B->>G: Start GUI after preparing face settings
    G->>G: Initialize LVGL, port and root
    alt Root displayed
        G->>S: Report first frame to confirmation
    else Missing system resources or unusable face
        G->>G: Show recovery view
    end
```

## What the panel shows

JBM leaves its last picture in the panel's memory, with the display on. It
ends at the latest when the GUI thread starts the panel's driver, which resets
the panel. On the watch it may end before: the regulator on PA30, a supply of
the panel and the touch controller, starts switched off. From the reset on the
panel is dark. Its driver leaves the display off and the brightness at zero
until a whole frame is in the panel's memory.

The [display worker](../../screen/screen.c) turns the display on with the
first frame LVGL draws, whatever that frame holds. It comes before the root:
`wm_start` returns `WM_STARTING` while the file worker reads the watch face,
and the GUI's loop runs meanwhile. `gui_init` therefore makes the display's
own screen, which lies under every page, black. LVGL's theme makes it nearly
white. The panel stays dark to the eye until the root's first frame, or the
recovery view's. JBM does the same to its screen before it draws.

The `qemu_hello` CTest checks every frame from the start to the watch face.
QEMU has no panel: the reset, the supplies and the brightness need the watch.

## Failure boundaries

- The catalog, the built-in applications followed by the system surfaces,
  is registered before the topic table is assembled from it. A catalog that
  fails validation stops startup.
- Topic table validation precedes port initialization. On a simulator the
  port supplies fake devices before service reads begin.
- The boot thread may wait for initial settings up to
  `CONFIG_JANUS_SVC_BOOT_WAIT_MS`. A late storage result must respect the
  defaults already made visible by the service.
- The GUI thread initializes optional EPIC support after `lv_init`, installs
  time callbacks and calls `port_gui`. The port supplies the display.
- `main_ui_start` checks the system mount and the result of `wm_start`. A
  [RAM image](../development/ram-image.md) goes on without the mount once its own
  copy of the files is on `/user`. Missing resources and failure to construct the root have separate recovery
  reasons. Neither reports a successful first frame.

The after-frame callback calls `confirm_ui_up`. This is one input to
[trial confirmation](../../services/confirm/confirm.c). An initialized
display alone cannot confirm a trial. The confirmation's thread also reads the
[version of JBM](device-info.md#systemboot_manager) then, and not before: until the
first frame the flash belongs to the watch face. Test failures with the broken-system
resource scenarios in [the test suite](../development/testing.md).
