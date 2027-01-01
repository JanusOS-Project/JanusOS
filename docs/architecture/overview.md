# Architecture at a glance

The watch runs two Zephyr applications at different times. The boot manager
selects an image. JanusOS starts background services and a single owner for
the interactive display. The QEMU port replaces hardware interfaces
so that a test can drive the same navigation and rendering code.

```mermaid
flowchart LR
    Boot[JBM] --> Main[JanusOS]
    Main --> S[Services]
    Main --> W[Window manager]
    W --> A[Application manager]
    A --> R[Runtime]
    R --> T[Application thread]
    T --> SDK[SDK]
    SDK --> R
    R <--> DC[Data center]
    S <--> DC
    DC <--> C[Companion]
    C <--> P[Link to a phone]
    W --> G[GUI]
    G <--> DC
    G --> L[LVGL]
    L --> D[Draw units and screen]
    D --> Z[Devices and ports]
    S --> Z
    P --> Z
```

Arrows show runtime interactions. For compile-time visibility see
[Layers](layers.md). For example, the application thread communicates with
the runtime through the SDK and the ABI. It cannot link the window manager.

## Follow a change through the system

| Question | First place to look | Follow through |
| --- | --- | --- |
| Why did a new image boot into recovery? | [Boot selection](boot-manager.md) | [Startup](startup.md) and [resources](resources.md) |
| How do I describe a page? | [Janus XML](ui-format.md) | [Resources](resources.md) and [graphics](graphics.md) |
| How does a tap update a label? | [Applications](applications.md) | [Runtime](runtime.md), [data center](datacenter.md) and [graphics](graphics.md) |
| Where does a crown turn go? | [Crown input and haptics](input.md) covers routing, page targets, Picker ranges and motor control | [Window management](window-management.md) and [Janus XML](ui-format.md) |
| Which font shows text in each language? | [Fonts and text for every language](text-fonts.md) | [Janus XML](ui-format.md) and [resources](resources.md) |
| How is Settings built without app code? | [Launcher destinations and system surfaces](system-surfaces.md) | [Window management](window-management.md) and [applications](applications.md) |
| How do the picture and the taps of a breathing session stay together? | [Breathing](breathing.md) | [Crown input and haptics](input.md#haptics-service) and [graphics](graphics.md#one-pass-over-a-scene) |
| Where do the version, model and serial number come from? | [Device information](device-info.md) | [Services](services.md) and [data center](datacenter.md) |
| Who decides where Back goes? | [Window management](window-management.md) | [Threads](threading.md) and [graphics](graphics.md) |
| How does a phone set the time or read the steps? | [Companion link](companion.md) for the code, the [protocol](companion-protocol.md) for the bytes | [Services](services.md#activity-history) and [data center](datacenter.md) |
| Who may write firmware or read the log over Bluetooth? | [The link's session](link-session.md) | [Firmware updates](firmware-update.md) |
| What survives a reset? | [Memory](memory.md) | [Storage](storage.md) and [firmware updates](firmware-update.md) |
| Who chooses sleep and CPU performance states? | [Power management](power-management.md) | [Power policy](../../power/) and [Zephyr integration](../../ports/cpu_freq.c) |
| Why does a page feel slow? | [Performance budgets](performance.md) | [Graphics](graphics.md) and [debugging](../development/debugging.md) |
| What did the watch do with its battery today? | [Power diary](power-usage.md) | [Power management](power-management.md) |
| How is a change to the steps or gestures judged? | [Replaying and recording movement](motion-recording.md) | [Services](services.md#motion-sampling) and [testing](../development/testing.md#replayed-movement) |
| Where does a battery reading come from? | [Services](services.md) | [Drivers](drivers.md) and [power management](power-management.md) |

For a runnable starting point, see [Getting started](../development/getting-started.md).
