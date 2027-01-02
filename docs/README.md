# JanusOS documentation

New to the project? [Build the simulator](development/getting-started.md),
then follow [startup](architecture/startup.md) to the first frame.
The [repository overview](../README.md) describes supported targets.
What a watch with a release cannot do, and what can go wrong, is in the [known issues](known-issues.md).
Read the [development instructions](../AGENTS.md) before changing code.

## Development

| Goal | Guide |
| --- | --- |
| Set up a workspace and run a watch | [Getting started](development/getting-started.md) |
| Find the source of a build input | [Build system](development/build-system.md) and [configuration](development/configuration.md) |
| Prepare a contribution | [Coding style](development/coding-style.md) and [testing](development/testing.md) |
| Try a change on a watch without installing it, or on a watch nobody knows | [JanusOS from RAM](development/ram-image.md) |
| Judge or change how the heart rate is found | [Judging the pulse](development/pulse.md) |
| Investigate a failure | [Debugging](development/debugging.md) |
| Change Zephyr or its modules | [Upstream patches](development/upstream-patches.md) |
| Give out a version | [Releases](development/release.md) and the [continuous integration](development/testing.md#in-continuous-integration) |

## Architecture

- Begin with the [overview](architecture/overview.md) and [dependency rules](architecture/layers.md).
- Follow [startup](architecture/startup.md), [threading](architecture/threading.md),
  [memory](architecture/memory.md) and the [runtime](architecture/runtime.md).
- Trace state through [services](architecture/services.md) and the
  [data center](architecture/datacenter.md).
- Follow [applications](architecture/applications.md) through
  [window management](architecture/window-management.md), [graphics](architecture/graphics.md)
  and [resources](architecture/resources.md).
- Describe pages with [Janus XML](architecture/ui-format.md), their text with
  [fonts for every language](architecture/text-fonts.md) and the crown with
  [input and haptics](architecture/input.md). Settings is built from
  [system surfaces](architecture/system-surfaces.md) and
  [device information](architecture/device-info.md).
- See how the system's own interfaces work: the [side key and the control
  center](architecture/control-center.md), [alerts and reminders](architecture/alerts.md),
  [steps](architecture/steps.md), [breathing](architecture/breathing.md) and
  [heart rate](architecture/heart-rate.md).
- Connect a phone through the [companion link](architecture/companion.md). Its
  [protocol](architecture/companion-protocol.md) is specified for both sides. What depends on the
  phone at hand goes by [what the phone can do](architecture/phone-features.md). What the phone
  plays is on the watch in [Now Playing](architecture/now-playing.md).
- Keep the user interface within its [performance budgets](architecture/performance.md).
- Inspect [drivers](architecture/drivers.md) and [power management](architecture/power-management.md),
  and find what is worth saving with the [power diary](architecture/power-usage.md).
- Try a change to the step counter or the wrist gestures on
  [recorded movement](architecture/motion-recording.md), on a watch, in QEMU or on the host, and
  [record a day](development/testing.md#recorded-wear) to try it on.
- Review [storage](architecture/storage.md), the [boot manager](architecture/boot-manager.md)
  and [firmware updates](architecture/firmware-update.md) together. Who may do any of it over
  Bluetooth is in [the link's session](architecture/link-session.md).

## Extend the system

| Area | Tasks |
| --- | --- |
| User interface | [Write an application](guides/writing-an-application.md), [add a page](guides/adding-a-page.md), [create a watch face](guides/creating-a-watchface.md) |
| System | [Add a service](guides/adding-a-service.md), [add a driver](guides/adding-a-driver.md), [port a board](guides/porting-a-board.md) |
| Hardware | [HK10 Pro Max family](hardware/hk10promax.md) and [SF32LB52x integration](hardware/sf32lb52x.md) |
