<p align="center">
  <img src="docs/images/icon.png" width="108" alt="">
</p>

<h1 align="center">JanusOS</h1>

<p align="center">
  An open source operating system for smartwatches, built on
  <a href="https://zephyrproject.org">Zephyr</a> and <a href="https://lvgl.io">LVGL</a>.
</p>

<p align="center">
  <a href="https://github.com/JanusOS-Project/JanusOS/actions/workflows/ci.yml"><img src="https://github.com/JanusOS-Project/JanusOS/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI"></a>
  <a href="https://github.com/JanusOS-Project/JanusOS/releases/latest"><img src="https://img.shields.io/github/v/release/JanusOS-Project/JanusOS" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--only-blue" alt="License: GPL-3.0-only"></a>
  <a href="manifest/west.yml"><img src="https://img.shields.io/badge/Zephyr-4.5-7929d2" alt="Zephyr 4.5"></a>
</p>

<p align="center">
  <a href="https://janusos-project.github.io/Janus-WebOTA/"><b>Install</b></a> ·
  <a href="#try-it-without-a-watch">Simulator</a> ·
  <a href="https://github.com/JanusOS-Project/Janus-App">Phone app</a> ·
  <a href="docs/README.md">Documentation</a> ·
  <a href="docs/known-issues.md">Known issues</a>
</p>

<p align="center">
  <img src="docs/images/watches.png" width="880" alt="Five watches: the settings, choosing a watch face, the watch face with the time, the steps and the battery, a question whether a computer may connect, and a paired phone">
</p>

JanusOS replaces the firmware of a smartwatch. You install it from a web page over Bluetooth, without opening the
watch, and pair it with your Android phone. The same code runs in a simulator, so you need no watch to work on it.

> [!WARNING]
> JanusOS is young and does less than the firmware it replaces. **There is no way back to that firmware without
> opening the watch.** Read the [known issues](docs/known-issues.md) before you install it.

## Features

- **Watch faces as packages.** A [face](docs/guides/creating-a-watchface.md) is a few files of XML, pictures and
  options. Nothing of it is compiled.
- **Pages without code.** Settings, panels and app pages are written in [Janus XML](docs/architecture/ui-format.md)
  and bound to live data.
- **Smooth on a small chip.** The screen is drawn with the watch's 2D engine, and a finger can catch every motion
  half way.
- **A crown you can feel.** Lists and pickers follow it, with a [tick of the motor](docs/architecture/input.md) for
  each step.
- **Made to last on a battery.** Deep sleep with the memory kept, a [processor clock](docs/architecture/power-management.md)
  that follows the load, and a Low Power Mode.
- **Steps and raise to wake**, tuned on [recorded movement](docs/architecture/motion-recording.md). A
  [reminder to get up](docs/architecture/alerts.md), if you want one.
- **Close at hand.** The side key, or a swipe up on the watch face, opens the
  [control center](docs/architecture/control-center.md): flashlight, brightness, vibration,
  [Do Not Disturb](docs/architecture/quiet.md) and more.
- **Your heart rate**, on a watch with the sensor: [now, through the day and at rest](docs/architecture/heart-rate.md#the-page).
- **A minute to breathe.** [Breathe](docs/architecture/breathing.md) leads you by the motor, with your eyes closed.
- **Your phone.** The [Android app](https://github.com/JanusOS-Project/Janus-App) sets the time and the language, copies
  the steps, and each finds the other. The watch shows [what the phone plays](docs/architecture/now-playing.md) and
  controls it. The app goes online only to look for new versions, and only if you let it.
- **Nobody connects without you.** The watch and the other side show the same [six digits](docs/architecture/link-session.md),
  and everything after your yes is encrypted.
- **Updates with a way out.** A new system is on trial until it has come up. If it does not, the
  [boot manager](docs/architecture/boot-manager.md) starts the one before it, or opens its menu for you to install again.
- **Apps kept apart.** Each app runs in [memory of its own](docs/architecture/runtime.md). One that crashes is cleaned
  up, and the watch goes on. The SDK is there, but a release has no apps yet.
- **English and Chinese**, with [fonts and line breaks](docs/architecture/text-fonts.md) made for more.

## Watches

| Watch | Chip | State |
| --- | --- | --- |
| HK10 Pro Max+ | SiFli SF32LB525 | **Released** |
| HK10 ULTRA3 | SiFli SF32LB525 | In the releases that have files for `hk10ultra3`. The first ones have none |
| HK10 Pro Max | SiFli SF32LB525 | Builds, but nobody has tried it on a watch yet |
| Simulator | Cortex-M33 in QEMU | For development and tests |

Do you have another watch with an SF32LB52 chip? Start with [porting a board](docs/guides/porting-a-board.md).

## Install

You need an HK10 Pro Max+, its charger, and Chrome or Edge on a computer or an Android phone. An HK10 ULTRA3 needs
a release [with files for it](docs/development/release.md#which-file-for-which-watch): each watch has programs of its own.

1. Put the watch on its charger, with at least 50% battery.
2. Open **[janusos-project.github.io/Janus-WebOTA](https://janusos-project.github.io/Janus-WebOTA/)** and follow the steps.

The same page updates JanusOS and repairs a watch on which it does not start.
All files are in the [releases](https://github.com/JanusOS-Project/JanusOS/releases). JanusOS and the boot
manager, JBM, each have their own, and
[which file is for what](docs/development/release.md#which-file-for-which-watch) says what each is.

## Try it without a watch

On Linux, with the tools that [Getting started](docs/development/getting-started.md) lists:

```sh
git clone https://github.com/JanusOS-Project/JanusOS.git
cd JanusOS
tools/setup.sh                 # fetches Zephyr and the other dependencies, several gigabytes
. .venv/bin/activate
export ZEPHYR_BASE="$PWD/third_party/zephyr"
export ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb
export GNUARMEMB_TOOLCHAIN_PATH="${GNUARMEMB_TOOLCHAIN_PATH:-/usr}"

west build -b mps2/an521/cpu0/janus -d build/qemu main
west build -d build/qemu -t serve
```

Then open <http://127.0.0.1:8081>. Use the mouse as a finger, and turn and press the crown on the page.

To build for a watch, see [Getting started](docs/development/getting-started.md#build-for-a-watch). Building installs
nothing.

## How it works

Two programs share the watch. **Janus Boot Manager** (JBM) runs first at every start, and is where a watch is installed,
updated and repaired. **JanusOS** is the system you wear.

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/architecture-dark.svg">
    <img src="docs/images/architecture-light.svg" width="880" alt="JanusOS from top to bottom: watch faces, launcher, settings and panels on the window manager and the GUI; beside them apps on the SDK and the runtime; the data center; and the services for time, power, health, settings and the phone. Next to it Janus Boot Manager. Both stand on the same link, DFU, boot, screen, drivers and Zephyr, on the watch or in the simulator">
  </picture>
</p>

- **Everything meets in the [data center](docs/architecture/datacenter.md).** A service publishes the battery level and
  does not know who shows it. A page, an app and a phone all get it the same way, so each can change without the others.
- **One thread owns the screen.** Files, flash and Bluetooth have [threads of their own](docs/architecture/threading.md),
  so that a slow write never holds up a frame.
- **An app is a guest.** It runs [without privileges](docs/architecture/runtime.md) and sees the SDK alone. The system
  can stop it at any moment and takes back all it had.
- **The [layers](docs/architecture/layers.md) are checked by the compiler.** Code that includes what its layer may not see
  does not build.
- **The system does not know the watch.** A board is described in its [devicetree](boards/) and a small [port](ports/). That is
  why the simulator runs the same code.

### What happens when

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/flows-dark.svg">
    <img src="docs/images/flows-light.svg" width="880" alt="Three ways through the system. A start: the boot manager picks the newest whole system and counts the start as failed, the services load the settings, the first frame is drawn, and after five seconds the count is cleared. A tap: the GUI thread wakes, the page makes an event or a command of it, a service or an app does the work, the data center has the new state, and the page shows it. An update: six digits are compared, the system goes encrypted into the free slot, is read back and checked, and has three starts to come up before it is confirmed; otherwise the boot manager starts the one before or opens its menu">
  </picture>
</p>

More on each: [the start](docs/architecture/startup.md), [a tap](docs/architecture/applications.md#follow-a-tap),
[an update](docs/architecture/firmware-update.md) and [who may connect](docs/architecture/link-session.md).

### Where to find it

| Directory | What is in it |
| --- | --- |
| [`main/`](main/) | JanusOS, put together |
| [`jbm/`](jbm/), [`boot/`](boot/), [`dfu/`](dfu/), [`link/`](link/) | The boot manager, which system starts, updates, Bluetooth |
| [`wm/`](wm/), [`gui/`](gui/), [`screen/`](screen/), [`assets/`](assets/) | What you see: windows, pages, drawing, fonts, faces and languages |
| [`services/`](services/), [`datacenter/`](datacenter/), [`companion/`](companion/) | What runs behind it, how it all talks, and the phone |
| [`runtime/`](runtime/), [`sdk/`](sdk/), [`apps/`](apps/) | Running apps, and writing them |
| [`boards/`](boards/), [`drivers/`](drivers/), [`ports/`](ports/), [`osal/`](osal/), [`power/`](power/) | The hardware, and when it sleeps |
| [`tools/`](tools/), [`tests/`](tests/), [`docs/`](docs/) | Building, checking and explaining |

The [architecture overview](docs/architecture/overview.md) goes on from here.

## Make something

| You want to | Read |
| --- | --- |
| Design a watch face | [Creating a watch face](docs/guides/creating-a-watchface.md) |
| Add a page or a setting | [Adding a page](docs/guides/adding-a-page.md) |
| Write an app | [Writing an application](docs/guides/writing-an-application.md) |
| Bring JanusOS to another watch | [Porting a board](docs/guides/porting-a-board.md) |
| Connect something else than the Android app | [The Janus Companion Protocol](docs/architecture/companion-protocol.md) |

## Contributing

Bug reports, watch faces, translations, code and new watches are welcome.

- Say what your watch did in an [issue](https://github.com/JanusOS-Project/JanusOS/issues), with the version from
  Settings, General, About.
- Before a pull request, read the [rules of the code](AGENTS.md) and run the
  [tests](docs/development/testing.md) of what you changed.
- Sign off your commits with `git commit -s`, and agree to the [contributor agreement](CLA.md).

## The Janus projects

| Project | What it is |
| --- | --- |
| **JanusOS** | The system of the watch, and its boot manager |
| [Janus-App](https://github.com/JanusOS-Project/Janus-App) | The Android app |
| [Janus-WebOTA](https://github.com/JanusOS-Project/Janus-WebOTA) | The web page that installs, updates and repairs a watch |

## License

JanusOS is free software under the [GPL-3.0-only](LICENSE).

It stands on [Zephyr](https://zephyrproject.org), [LVGL](https://lvgl.io),
[littlefs](https://github.com/littlefs-project/littlefs), SiFli's HAL, Expat, nanopb and Mbed TLS, on the step counter of
[Espruino](https://www.espruino.com), and on the fonts Instrument Sans, Noto Sans SC and Material Symbols. Each keeps its
own license. The `NOTICE` of a release has them all.
