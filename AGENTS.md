# Developing JanusOS

Read this file and every applicable `AGENTS.md` from the repository root down
to each directory you change. For cross-layer work, read both sides of the
interface. Local instructions refine the rules here. If instructions disagree
with the implementation, trace the call path and check the tests before
changing either.

## Find the owner

Start with the [architecture map](docs/architecture/overview.md). The two
firmware entry points are `main/` and `jbm/`. The top-level CMake file builds
the JanusOS module for those applications and for tests.

- `osal/` supplies kernel primitives. `runtime/` owns application execution,
  memory domains and the call boundary. Application code consumes `sdk/`.
- `services/` owns system state. Use `datacenter/` topics for state, events,
  queries and commands. Keep LVGL out of services and application threads.
- `wm/` owns foreground policy, navigation, pages and system surfaces. `gui/`
  owns view construction, binding, gestures and presentation. Only the GUI
  thread operates on live LVGL objects. Hand results back to that thread.
- `power/` owns portable display, performance and idle decisions. Keep clock
  selectors, voltage levels and wake pins in SoC, driver and board code.
- `screen/` integrates display and input. `ports/` adapts the firmware to its
  environment. Describe hardware in `boards/` and `dts/`.
- Physical input flows from `screen/` and `ports/` into `wm/`. WM routes it
  through the top layer, and the layer's owner decides what it means. Code
  below `wm/` never calls a particular system surface such as the launcher.
- Keep dependency visibility narrow. Public headers live under a layer's
  `include/` directory. Use `janus_add_layer` and private backends to isolate
  Zephyr interfaces. Do not widen include paths to make a layer violation compile.

## Prefer native Zephyr integration

1. Look for a suitable Zephyr subsystem, binding and driver in the pinned tree.
2. If an existing driver is incomplete, extend it with a focused
   [upstream patch](docs/development/upstream-patches.md).
3. If the subsystem exists but the device lacks support, implement a driver
   against that API. Where no API fits, define a small device class using the
   Zephyr device model. Document the missing semantics.
4. Use vendor manuals, CMSIS register definitions and SDK code to understand
   hardware. Prefer register access inside the owning driver over a vendor HAL
   runtime dependency. Justify exceptions with the missing functionality,
   affected builds, alternatives and test evidence. Name the owner of clocks,
   reset, interrupts, cache maintenance and suspend/resume. Keep HAL types private.

Keep board wiring in devicetree, configurable features in Kconfig and policy
above drivers. Give hardware waits a bound and define recovery. Do not bypass
another driver's ownership of a peripheral. See [driver design](docs/architecture/drivers.md).

## Design a mechanism before using it

Write the design under [docs/architecture](docs/architecture/) and have it
reviewed before code that adds a Janus XML element or attribute, a runtime
call or event, a data center topic or a field in a shared WM or GUI structure.
Name the owning layer, the general rule it follows and the cases it must
cover beyond the one at hand. Record the native Zephyr or LVGL facility you
considered and why it does or does not fit.

Extend a mechanism instead of working around it. Do not select behavior by
comparing layer, page or object names, pick "the first matching" object
implicitly or pass unhandled input to one particular owner. When a mechanism
cannot express a case, propose its generalization.

Build interfaces for every supported language. A page must not depend on one
font happening to cover all of them, and text must not assume one script.

## Make the change

- Match the surrounding C style and `.clang-format`. Declare variables at the
  start of a block. Keep comments in English and explain constraints, units,
  ownership and failure behavior. Document public APIs and return values.
- Keep platform branches out of apps. Prefer a simulated device or a port
  implementation. Preserve error handling when a device or resource is absent.
- Use the project's logging facilities. Keep diagnostics optional and avoid
  logging every frame or interrupt. Do not change release versions as part of
  unrelated work.
- Keep blocking I/O and unbounded waits off the GUI thread. Define which
  context owns a buffer until asynchronous work completes, fails or is cancelled.
- Keep a change to what the user sees or touches within the
  [performance budgets](docs/architecture/performance.md). Never prepare at every
  opening what the last one prepared. Never keep work the user waits for from
  running while something moves.
- Keep dependencies pinned. Represent changes to upstream sources in
  `zephyr/patches.yml` and `zephyr/patches/`. Never rely on local edits under
  `third_party/`.
- Keep hardware operations separate from compilation. State the intended
  model, storage effects and recovery path before proposing a device test.
  Never infer permission to program or erase a watch from a build request.

## Verify and submit

Use the [setup instructions](docs/development/getting-started.md) and
[test matrix](docs/development/testing.md). Add a regression test for the
behavior you change. Check both JanusOS and JBM on QEMU when changing shared code.

How much to run, and when:

- While working, run only the tests of what is new or was changed.
- Run the full set once, after everything planned is done.
- When something fails, amend the fix into the commit it belongs to and rerun
  only what failed. A commit that is already pushed is not amended. Its fix is
  a new commit.

For hardware-specific work, distinguish build results from measurements on
the device. Record the target, configuration, observed results and gaps.
A change to a page, a motion or an input path needs numbers from the watch
beside the launcher's: the time from the touch to the first motion, and the
frames a second. A passing step table alone says nothing about speed.

Run `python3 -I tools/check/check.py` from the activated environment. Keep
generated artifacts, machine-specific paths, credentials and personal notes
out of commits. Make focused commits with a subsystem prefix and a body that
explains the reason. Include a DCO sign-off with `git commit -s`. Cryptographic
signing is separate and optional for development commits. See [CLA.md](CLA.md).

The [workflows](.github/AGENTS.md) check each push to `main` or `dev/**` and each pull request,
and put up a draft of the program that a tag names. Making that tag and publishing the draft are the
maintainer's ([Releases](docs/development/release.md)). Never do either as part of a change.

## Documentation maintenance

The root and subsystem `AGENTS.md` files are project documentation. When
adding a subsystem, include an `AGENTS.md` in its root directory and document
its design under [docs/architecture](docs/architecture/) in the same commit.
Describe its responsibilities, interfaces and dependencies in the architecture
guide. Explain how to change and test it in the subsystem's `AGENTS.md`.

For every code change, review the affected subsystem `AGENTS.md` files, this
root `AGENTS.md`, [README.md](README.md), and the relevant architecture documents
and development guides. Update affected documents in the same change. Check
interfaces, configuration defaults, build commands, tests and diagrams against
the implementation. A change is complete when that review is done and all
necessary updates are included. Leave accurate documents unchanged.
