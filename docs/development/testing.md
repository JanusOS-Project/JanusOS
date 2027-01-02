# Testing

Use the [activated workspace](getting-started.md) with the Arm environment
configured for a full run. Keep build outputs separate from source files.

```sh
python3 -I tools/check/check.py
python3 -I tools/check/test_check.py
python3 -I tools/test_gen_font_family.py
python3 -I tools/test_gen_font_subset.py
python3 -I tests/scripts/test_board_root_bindings.py
python3 -I tools/release/test_release.py
python3 -I tools/link/vectors.py --check
tests/run.sh
```

[The runner](../../tests/run.sh) repeats the first seven checks. It continues
after individual failures and summarizes them at the end. Read its exit status
and skipped cases. The default output directory is `build/tests/`.
The `generated` check reruns `tools/gen_emoji_table.py --check` and reports
an emoji table that does not match its Unicode inputs. The `fonts` check
builds `gui/fonts/` with the host C compiler and resolves every text style in
every language of the system's and each face's packs; it reports characters
without a glyph, `lang.scripts` without a family, a `lineHeight` below the
fonts' envelope and rejected font families. It checks the text of a
`Repeat`'s items against the source the `Repeat` names, or reports why it
cannot; the list of the languages, which is not in the tree, it makes from
the packs with the build's generator. The main build runs it as the
`font_coverage` CTest, on the `family.txt` and `coverage.txt` that build
made. The `legible` check reports a text of a system page below 24 px, or
below 19 px for the notes it lists with their reasons, and one with a contrast
below 4.5:1 against what its page puts under it. It does not see what C colors.
The tests of the font family generator and of the RAM image's
font cut ([The volume](ram-image.md#the-volume)) build synthetic fonts with
fontTools, which `tools/setup.sh` pins. `tests/scripts/test_mksys.py` checks
page envelopes and, on files made at test time, the `Repeat` sources that
`tools/mksys.py --check-pages` accepts and rejects, each limit at and over
its value, with the line the reader stops at. Those sources are read by the
page reader's own `repeat.c`, built with the host C compiler
(`tools/repeat_tool.c`); without a compiler, `mksys.py` makes no image.
It also runs `tools/gen_lang_index.py`, which lists the languages for
`lang/index.txt`, on packs it takes, in any order, and on each kind it
rejects.
`tests/scripts/test_pulse.py` runs the cases of `tests/pulse/` on the host with the C compiler's checks of
memory and overflow, and then with one fault after the other in the pulse module, each of which they
must notice ([Judging the pulse](pulse.md#the-tests)).
`tests/scripts/test_board_root_bindings.py` has two parts: `BoardRootBindings`
validates the board-root bindings (`hk,hk10promax` and `janus,mps2-an521`)
against Zephyr's `edtlib` with synthetic DTS fixtures (valid `model`, missing
required `model`, non-string `model`; root nodes have no defaults or disabled
instances), and `RealBoardBuilds` checks the generated root `compatible`,
`model` and `DT_N_P_model` in each build directory named by
`JANUS_BOARD_BUILD_MAIN`, `JANUS_BOARD_BUILD_WATCH`, `JANUS_BOARD_BUILD_PLUS`
and `JANUS_BOARD_BUILD_ULTRA3` (skipping unset variables and failing if a named
build is missing `zephyr/zephyr.dts` or `devicetree_generated.h`). `tests/run.sh`
runs the fixture check early and runs `RealBoardBuilds` against its own fresh
`main` builds after all four complete.

| Coverage | What to look for |
| --- | --- |
| Source checks and checker tests | Diagnostics by rule, file and line |
| Browser tools | Node test results and skipped optional fixtures |
| Release scripts | The version of each program at each kind of commit, what stops a release and what stops its files from going out ([Releases](release.md)) |
| Twister on QEMU | Full Cortex-M33 suite and portable power policy on Cortex-M3, with matching output on both runs |
| JanusOS and JBM CTest | Script assertions, screenshots, boot and recovery behavior |
| `tests/run.sh --ultra3`, in builds of its own | JanusOS's CTests at the size of the [ULTRA3's screen](#the-ultra3s-screen), which a run without the option leaves out |
| CTest label `companion`, in builds of their own | The link to a phone over a virtual radio ([below](#a-phone-for-qemu)). Not part of `tests/run.sh` |
| `.github/ci.sh e2e`, in builds of its own | A watch from its first JBM on, with JBM, JanusOS and the web page's library ([below](#the-life-of-a-watch)). Not part of `tests/run.sh` |
| Watch builds and host-side checks | Every model's variant, image layout and development configuration, and that each program has its own watches' panels and each JBM serves those watches alone. JanusOS for the HK10 ULTRA3 as a RAM image |

The application lifecycle test keeps the watch face in view for a full
cycle of its ten second digits before opening apps. This exercises the
glyph cache independently of the launch cadence. Compare live blocks,
payload and staged resources after each drain at the same resting state.

Node tests depend on Node being available. Signed and stock package tests use
optional external fixtures. Report skipped cases separately and keep private
material out of the repository. A watch build and its host-side checks do not
exercise a physical panel or power supply.

JBM restore tests verify the selected slot in the simulated NAND after
cancelling and retrying on each watch model, starting from either slot.
The sparse installation test compares each programmed page with the recorded
package and verifies that skipped pages remain erased.
The JBM bench test checks the battery threshold on a simulated supply.
The RAM test `jbm_q_ram` rejects installation on an unknown model, receives a
RAM package off the charger, checks its contents and reports the handoff
through semihosting. It verifies that both partition tables remain unchanged.
The [boot chain](#jbms-boot-chain) does the same on the other kinds of watch. A
JBM built without the RAM load refuses the package. `jbm_q_charger_unknown` and
`jbm_q_charger_known` run one script on a watch JBM does not know and on one it
does: the first one's charger gets no register write, the second one's is set up
once its model is known, its current going with the screen. `jbm_q_charger_ultra3`
runs it on an HK10 ULTRA3. `jbm_chain_charger`
looks at that over whole starts, a watch taken over and a silent start among
them. All of them check that a start looks for the model once at most, and with
the screen on by then. The simulator has no reset cause, so none of them wakes
up from power-off. `jbm_q_off_unknown` asks a watch JBM does not know to power
off, as the web page and as a button of the watch, in the menu, over the
restore's question and during a backup: all of it is refused, the backup ends
whole, and a finger where other menus have "Power off" finds "Restart".
`jbm_q_off_known` and `jbm_q_off_ultra3` have the same finger power off a watch JBM
knows, and `jbm_chain_off` asks each kind of watch.

The simulator's JBM [serves](../architecture/boot-manager.md#the-watches-a-jbm-serves) every
watch, a watch's own only those of one kind. Two more builds are as the watches' are,
each with one of `CONFIG_JBM_SERVES_PROMAX` and `CONFIG_JBM_SERVES_ULTRA3` off. In these
`jbm_q_unserved`, `jbm_q_charger_unserved` and `jbm_q_off_unserved` put JBM on a watch of
the other kind: no package is taken, the menu and the web page say why, and its charger and
powering off are as on a watch JBM does not know. The restore tests run there too.

JBM's simulator has the watch's touch
controller, emulated, and its driver. Its supply comes
on with the simulated panel, and every finger goes through both. `jbm_q_touch` checks that the
controller is started after the panel and before the model is looked for, that no reset came without
the supply, that a finger allows a client, and that one on the dark screen only lights it.
`jbm_q_touch_broken` starts JBM with a controller that is silent, one that answers nonsense and
a bus held low, and `jbm_q_touch_no_panel` without a panel: the menu, the link and the keys have to be
there. In a watch build `jbm_touch_start` reads from the ELF which driver has the controller
and that the start leaves it to the screen. `jbm_q_menu_shot` captures the
menu screen with `--shot` and asserts non-blank lit pixels. QEMU does not execute the
transferred watch image. The suite does not interrupt every step of a
whole-chip restore. Validate reset retention, physical flash recovery,
timing and energy separately.

### JBM's boot chain

A second JBM build runs start after start on one flash file, each start a
QEMU of its own. [boot_chain.py](../../jbm/tests/boot_chain.py) plays the
watch's boot loader and JBM's trampoline between them and documents its
commands and what each test asserts. The tests need four more builds: one
that hangs before it is up, one each that crashes and that spins with
interrupts locked as soon as its start is counted, and one for another kind of watch:

```sh
options=(-DEXTRA_CONF_FILE=$PWD/jbm/boards/mps2_chain.conf
    -DEXTRA_DTC_OVERLAY_FILE=$PWD/jbm/boards/mps2_chain.overlay)
for test in STALL EARLY_FAULT EARLY_SPIN; do
    west build -b mps2/an521/cpu0/janus -d build/jbm-$test jbm -- \
        "${options[@]}" -DCONFIG_JBM_TEST_$test=y
done
west build -b mps2/an521/cpu0/janus -d build/jbm-unserving jbm -- \
    "${options[@]}" -DCONFIG_JBM_SERVES_PROMAX=n
west build -b mps2/an521/cpu0/janus -d build/jbm-chain jbm -- \
    "${options[@]}" -DJBM_CHAIN_STALL_BUILD=$PWD/build/jbm-STALL \
    -DJBM_CHAIN_FAULT_BUILD=$PWD/build/jbm-EARLY_FAULT \
    -DJBM_CHAIN_SPIN_BUILD=$PWD/build/jbm-EARLY_SPIN \
    -DJBM_CHAIN_UNSERVING_BUILD=$PWD/build/jbm-unserving
ctest --test-dir build/jbm-chain -R '^jbm_chain_' -j8 --output-on-failure
```

Without one of the four `JBM_CHAIN_*_BUILD` the tests that need it are not
registered, and CMake says so. A failed test names the log of the start it
failed at, in `build/jbm-chain/chain/<test>.bin.logs`.

To rehearse an update from one build to another by hand, take a watch over
with the old build, then send it an update that starts the new one:

```sh
chain() {
    python3 -I jbm/tests/boot_chain.py --bridge build/jbm-chain/bridge/janus_bridge \
        --program A=old.elf --program B=new.elf --flash /tmp/watch/flash.bin "$@"
}
chain --tables build/jbm-chain take
chain run jbm/tests/self.bridge
chain run
```

`run` prints what the tables, the boot record and the retained memory say at
its end. The old program must be built with `mps2_chain.conf`, or with the
options in it, to take a watch over and to receive an update. The new one
also needs `mps2_chain.overlay` to know that it is on trial and which slot
it was started from.

## In continuous integration

[ci.yml](../../.github/workflows/ci.yml) runs for each push to `main` or to a
branch `dev/...`, for each pull request, by hand and as a part of a
[release](release.md). Each of these runs all the jobs below, so a push to a
`dev/...` branch builds and tests as much as one to `main`, and with a pull
request open from that branch twice, for the branch and for the merge. A newer
push cancels the run before it. The jobs run side by side and need no secret.
What each does is in [ci.sh](../../.github/ci.sh), which knows nothing of GitHub
and runs in any [activated workspace](getting-started.md):

| Job | Command | What it runs |
| --- | --- | --- |
| Style and documents | `.github/ci.sh style` | The checker, clang-format among it, and its own tests |
| Tools | `.github/ci.sh host` | The tests of the scripts, of the release scripts and of the browser tools, with SiFli's published example keys for signed packages |
| QEMU, one job each | `.github/ci.sh qemu main`, `main-apps`, `main-trace`, `main-replay`, `main-record`, `main-pulse`, `main-ram`, `main-ultra3`, `jbm`, `jbm-debug` | JanusOS and JBM built for QEMU, plain and as the release's variants, each with all its CTests, JanusOS with the [tests' applications](#the-tests-applications), with the [ULTRA3's screen](#the-ultra3s-screen), on [replayed movement](#replayed-movement) and [recording it](#recorded-wear), [recording light](#recorded-light), and the [RAM image](#the-ram-image) with the JBM that starts it |
| QEMU, jbm-chain, 3 parts | `.github/ci.sh qemu jbm-chain 1/3` | JBM's [boot chain](#jbms-boot-chain), its four builds in each part. Without a part it runs all the tests |
| Phone, one job each | `.github/ci.sh phone web`, `link`, `unowned`, `whole`, `ram` | JanusOS with a radio, and the CTests of the [link to a phone](#a-phone-for-qemu), the last with the address of the [RAM image](#the-ram-image). A run without Bumble fails here instead of being skipped |
| The life of a watch | `.github/ci.sh e2e quick` | One case of each kind with the library of the web page, Janus-WebOTA's `main` ([below](#with-the-web-page)) |
| Twister, 4 parts | `.github/ci.sh twister 1/4` | Every configuration under `tests/`, on the Cortex-M33 and the Cortex-M3 |
| Firmware, one job a model | `.github/ci.sh watch hk10promaxplus`, `hk10ultra3` | The builds of [variants.json](../../tools/release/variants.json) for the watch, with their CTests |

A warning in a build fails its job, but for the few that
[build.py](../../tools/release/build.py) and `ci.sh` name with a reason. `JOBS`
sets how many things a job does at once. A failed job keeps its logs and
screenshots for 14 days in an artifact named `failed-<job>`.

A part of the boot chain, such as `2/3`, is every third of its CTests from the
second on, in the order CMake registers them, so a new test is in one part by
itself. The takeovers other tests start from are set up in each part that needs
them. A part that does not exist or has no test fails. On two processors the
builds take about 9 minutes and all the tests about 40, so a part takes up to 25
of its job's 45. When the parts grow towards that limit, raise their number in
`ci.yml` and in the table above.

Those times are from GitHub's machines for a private repository, which have two
processors. Those for a public one, `ubuntu-24.04` among them, have
[four, and 16 GB of memory](https://docs.github.com/en/actions/reference/runners/github-hosted-runners#standard-github-hosted-runners-for-public-repositories).
The limits were set by the two.

The jobs use the Arm GNU toolchain 14.3.Rel1 and QEMU 11.1.4, both fetched at a
pinned version and checked by their SHA-256
([setup](../../.github/actions/setup/action.yml)). QEMU is compiled once and
then kept. Ubuntu 24.04 has QEMU 8.2.2, which passes all of Twister and of JBM's
CTests but fails `qemu_clock_rate`: the board counts 4 s there while 8 s of the
machine's time pass.

Some of what [the runner](../../tests/run.sh) does is left out. Run it for a
shared change before asking for a review:

- the second run of Twister, whose output has to match the first;
- the builds for a watch on the bench, JBM's with the shell, JBM's test of a
  bench supply, and that of a JBM built without the RAM load;
- the builds with the checks of retained memory and with timer idle alone;
- the test of the board root bindings against the watch's builds.

The CTests with the label `companion` are not part of the runner, as they need
builds and a Python of their own ([below](#a-phone-for-qemu)). Nor is
[the life of a watch](#the-life-of-a-watch), which needs a checkout of Janus-WebOTA.

### With the web page

A change here can break the web page that is out, and one there can break this. So every run of
`ci.yml` tries its commit with the `main` of Janus-WebOTA, and a [release](release.md) with the
commit that is out, `quick` in one job and `long` in 8 parts. Where a change needs both sides, start
the workflow by hand and give the branch of Janus-WebOTA as `webota`:

```sh
gh workflow run ci.yml --repo JanusOS-Project/JanusOS --ref <branch> -f webota=<branch>
```

[e2e.yml](../../.github/workflows/e2e.yml) runs [the life of a watch](#the-life-of-a-watch),
`.github/ci.sh e2e`, with a commit of JanusOS and one of
[Janus-WebOTA](https://github.com/JanusOS-Project/Janus-WebOTA). It starts only when another
workflow calls it, from either repository:

```yaml
permissions:
  contents: read
jobs:
  e2e:
    uses: JanusOS-Project/JanusOS/.github/workflows/e2e.yml@<commit of JanusOS>
    with:
      janusos: main
      webota: ${{ github.sha }}
```

| Input | What it is |
| --- | --- |
| `janusos` | A commit, branch or tag of JanusOS. Required |
| `webota` | The same of Janus-WebOTA. Required |
| `cases` | `quick`, the default, or `long` |
| `parts` | The number of jobs to deal the cases out to, 1 by default |

Neither commit has a default, and an empty one fails. The job `The commits` finds what a branch
is at, writes both commits to the log and gives them to all parts, so that they test the same
when a branch moves. JanusOS is checked out at the root of the workspace and the page in
`build/webota`, whichever repository calls. The scripts, the actions and the pinned tools are
therefore those of the JanusOS that is tested, and only `e2e.yml` itself is that of the commit
after the `@`. No secret is needed, as both repositories are public and the keys are SiFli's
published ones.

Before anything is built, `The commits` also runs that repository's `.github/ci.sh words`: each
sentence JBM can send, in the source that is tested and in that of every release of JBM, has to be one
that the page has a reason and a text for. It fetches the releases' tags from GitHub, and fails if it
gets none or if the check leaves one out. It fails too with a commit of Janus-WebOTA that has no
`words` yet. In a checkout of Janus-WebOTA, with one of JanusOS that has the tags:

```sh
JANUS_OS=~/janusos .github/ci.sh words
```

So a new sentence in JBM needs its text in Janus-WebOTA first, and a release needs that text to be on
the page that is out.

With four processors a job builds three programs at a time and runs two cases at a time. Most of
`quick` is its 7 builds, and a part of `long` makes 11. On another machine, told to do four things
at once, the builds of `quick` took 18 minutes with nothing kept from before and its cases 5. The
limits, 60 minutes for `quick` and 90 for a part of `long`, leave room for a first run, which also
compiles QEMU. They have not been held against a run on GitHub yet.

### On your own machine

[act](https://nektosact.com) runs the workflows in containers like GitHub's, with
docker and the image `ghcr.io/catthehacker/ubuntu:act-24.04`.
[act.sh](../../.github/act.sh) gives it the options they need. Nothing goes to
GitHub, whatever the workflow:

```sh
docker pull ghcr.io/catthehacker/ubuntu:act-24.04
.github/act.sh ci -j style
.github/act.sh ci --concurrent-jobs 1
```

act takes the tree as it is, uncommitted changes too, without what `.gitignore`
names. A release needs a clone with the tags of the last releases, and with its own
unless it is a rehearsal ([Make a release](release.md#make-a-release)). The first run fetches the
toolchain and the dependencies and compiles QEMU. `build/act` keeps them for the
next one, some 2 GB. Remove it to start over. With 4 processors a job, a whole run
of `ci` took 50 minutes here one matrix after the other.

`actions/checkout` wants a token to fetch another repository, a public one too, and act has
none. So [the life of a watch](#with-the-web-page) and a release's verification need
`-s GITHUB_TOKEN=<token>`. A token without any permission is enough. A release also runs the long
set of the life of a watch, which takes hours on one machine. `-j verify` runs that job with those
it needs, and not the long set.

Three things differ from GitHub:

- act 0.2.99 cannot keep artifacts: its server allows an upload and then
  refuses it. Under act the
  [handover](../../.github/actions/handover/action.yml) between jobs is a
  directory outside the containers, `build/act/handover`. What a failed job
  kept is there too.
- `actions/checkout` copies the tree instead of fetching a commit.
- The job that makes the draft lists what it would upload and ends.

## Power controls

Run the `qemu_battery` and `qemu_power_menu` cases together. Both assert
lit pixels on their captured frames (`low.png`, `saver.png`, `critical.png`,
`controls.png` and `power_menu.png`). Inspect
the English and Chinese frames in the port test directory. Verify
that an alert queued while dark waits, the critical notice requires
no setting change, the latest preferences survive saving and external
power forces a saver exit. Confirm that cancellation and a full slide
still have distinct outcomes: the slide's is the port's line that a simulator stays on. Run `qemu_lang_switch` to verify runtime
`zh`/`en` switching across the face picker and power menu, and
`qemu_face_pick_cancel` to verify dismissing the face picker after scrolling
keeps the active face.

Run `tests/touch_wake` and `tests/display_pm` for the input handoff.
Verify scanning with device PM disabled, explicit actions and runtime
references. A second client must keep a runtime input active. Check both
touch wake settings with PM and check a fully powered-down panel and a
blank panel that retains power on the board. `janus.touch_wake.late` has the
controller as JBM does. It resets it before its supply is on, which has to leave it asleep, then starts
the driver, breaks the controller in each way and mends it.

Run `tests/panel` after a change to a panel's driver or to `screen/`. It takes the screen dark and
back with JBM's draw buffer and with JanusOS's. Each time the panel has to show the frame that was
drawn, and black if a part of it is missing. Then a bar grows, shrinks and fades beside a line that moves,
in areas of a few pixels, over a bus that reads them late. After each frame the panel has to have the
screen as it is drawn whole.
`janus.panel.sh8603` does so with the panel of the [HK10 ULTRA3](../hardware/hk10promax.md#the-ultra3), and looks at
what its driver sends: the start to the byte and with its waits, windows on multiples of four pixels wherever
LVGL draws, the brightness, and the panel off and on again. An IC that answers anything else after its reset is
sent nothing.

Run `tests/probe` after a change to [`probe`](ram-image.md#a-display-nobody-knows), the commands for a watch
whose display nobody knows. It runs each as a line of the shell, against a panel on simulated pins: what is
refused, what goes out on the bus, and that the output is whole.

### The RAM image

The tests on a watch run in a [RAM image](ram-image.md), a JanusOS that JBM loads into RAM and that
never writes the flash. Build one with `-DJANUS_RAM_IMAGE=ON`, or let QEMU go through it with a
JBM beside it:

```sh
chain="-DEXTRA_DTC_OVERLAY_FILE=$PWD/jbm/boards/mps2_chain.overlay"
west build -b mps2/an521/cpu0/janus -d build/jbm-ram jbm -- \
    "-DEXTRA_CONF_FILE=$PWD/jbm/boards/mps2_chain.conf" "$chain"
west build -b mps2/an521/cpu0/janus -d build/main-ram main -- \
    -DJANUS_RAM_IMAGE=ON "$chain" "-DJANUS_RAM_IMAGE_JBM_BUILD=$PWD/build/jbm-ram"
ctest --test-dir build/main-ram -R ram_image --output-on-failure
```

The overlay keeps what a watch keeps over a reset, JBM's word on the start and the count of starts among
it. Without `JANUS_RAM_IMAGE_JBM_BUILD` the tests with a JBM are left out, and configuration says so.

| Test | What it holds |
| --- | --- |
| `qemu_ram_image_blank`, `_foreign`, `_read_only`, `_no_size` | [ram_image.py](../../tests/scripts/ram_image.py): JBM loads a program into RAM, then the image starts as JBM's trampoline does it. The flash is as it leaves the factory, or full of another vendor's data, or that on a chip the driver does not know, or on one that does not tell its size ([simnand.py](../../tools/simnand.py), `chip`). The image shows its face, stays up for longer than a trial takes, and says nothing of a damaged system, of a confirmation or of formatting. The flash file is then byte for byte what it was |
| `qemu_ram_image_installed` | The same beside a JanusOS on trial with two failed starts. The image neither confirms it nor clears the count, not even when it is told that it was started as that slot |
| `ram_image_seed` | The files the image carries against `sys.img`. Every file but those of a family left out equals it. Each cut family has the same files, whose fonts map every code point of the original that the text on the image can show, computed there independently of the generator from the image's texts, pages and the `Repeat` sources they name, with the original's glyph metrics and head, hhea and OS/2 but for the fields that describe the glyph set. It does not require the kept set |
| `qemu_ram_image` | A start with a readable system image of before, whose `/sys/fonts` has no family of today's: the face comes from the volume, without the recovery view |
| `qemu_ram_image_text` | The same start, then the face, the launcher, the power menu and the face picker in Chinese and in English. No glyph may be missing, and the face's labels must have the size and place they have in the main build |
| `qemu_link_ram_image` | The [address](../architecture/link-session.md#three-addresses), in a [build with a radio](#a-phone-for-qemu): [ram_image_link.py](../../tests/scripts/ram_image_link.py) sends JBM a program for RAM over the air and starts the image as its trampoline does, twice. The image is at neither of the watch's two addresses, and at another one the second time. The client's key is good at each, and JBM is at its second address after it |
| `qemu_ram_lease_*` | An image that [gives the watch back by itself](ram-image.md#without-a-hand-on-the-watch), in the same build with a lease of 10 to 18 s: [ram_lease.py](../../tests/scripts/ram_lease.py) has JBM take and start it, and JBM has to open its menu after it. `alone`: it restarts a lease after its start and not before. `allowed`: not while an allowed client is there, and a lease after that one is gone. `stranger`: a client that is not allowed changes nothing. `power_off`: the power menu's is refused. `life` needs a build with a lifetime, and `crash`, `hang`, `hang_locked` and `no_radio` each one with that fault, and such a build has no other of these tests. `life`: an allowed client is there all the time, and it restarts at the end of the lifetime |

The builds of `qemu_ram_lease_*` are the two of `.github/ci.sh phone ram`, the image with these options more,
and `-DCONFIG_JANUS_RAM_TEST_LIFE_S=30` for `life` or `-DCONFIG_JANUS_RAM_TEST_FAULT_<fault>=y` for a fault:

```sh
-DCONFIG_JANUS_RAM_TEST_LEASE_S=15 -DCONFIG_JANUS_RAM_TEST_FAULT_S=5
```

The other CTests run in such a build too, but for those that need `/user` to stay over a restart or to have
its real size, or `/sys` to be missed: they are disabled there. Run
`tools/test_gen_font_subset.py` after changing the generator of the cut fonts.

The volume starts over at each boot. Do not run tests of what storage keeps, or of a power cut,
with an image. Repeat the battery and power-menu cases on QEMU with the option off and on.

The screen of the two tests below is dim: [`watch_test.conf`](../../tests/support/watch_test.conf) sets
`CONFIG_JANUS_SETTINGS_DEFAULT_BRIGHTNESS` to 15 percent. A test holds one picture for longer than anyone
wears it, and an AMOLED screen keeps a trace of a bright one. Never hold a white or bright picture still
on a watch. A plain image has the normal brightness: pass
`-DCONFIG_JANUS_SETTINGS_DEFAULT_BRIGHTNESS=15` when it is to lie on a bench.

### Motor timing on the watch

`-DJANUS_TEST_RAM_HAPTICS=ON`, with `-DJANUS_RAM_IMAGE=ON`, adds the
[watch timing test](../architecture/input.md#watch-timing-test) to a
RAM image of the HK10 Pro Max+ (`hk10promax/sf32lb525uc6/plus`).
Configuration rejects another board, a missing `gpio-erm` motor or input
thread, a screen timeout other than 10 s, a haptics profile other than
20, 40 and 60 ms, and log settings that would drop its info lines. Only
the haptics service's own battery read is redirected; normal images
contain none of the test. Boot it from RAM with the watch idle, on, and
on a normal battery reading, then read the retained log. The run starts
7 s after the root, waits for the panel to turn off by itself and ends
with one `haptics test: pass:` or `haptics test: FAIL:` line that counts
failures, pulses, samples and lost samples. The `window` and `pulse`
lines before it give each window's bounds and expectation and each
pulse's width bounds and start gap in milliseconds. A build or a QEMU
run is not a measurement.

### Step tables on the watch

`-DJANUS_TEST_RAM_STEPS=<name>`, with `-DJANUS_RAM_IMAGE=ON`, adds a
watch test written as a table of steps to a RAM image of the
HK10 Pro Max+:

```sh
west build -b hk10promax/sf32lb525uc6/plus -d build/steps main -- \
    -DJANUS_RAM_IMAGE=ON -DJANUS_TEST_RAM_STEPS=settings_about
```

The tables `crown_pages`, `daily_speed`, `launcher_preview`, `page_close`,
`settings_language` and `ui_speed` go to the [tests' applications](#the-tests-applications), or need
the grid of a launcher that has them: add `-DCONFIG_JANUS_TEST_APPS=y`, without
which they do not compile. The others expect the firmware's own launcher.

| Name | Test |
|---|---|
| `crown_pages` | The [page crown test](../architecture/input.md#page-crown-test-on-the-watch) on `hello3`'s pages |
| `daily_pages` | What a day opens, in English and then in Chinese: the [control center](../architecture/control-center.md) over the face, a page of Settings, the launcher, [Steps](../architecture/steps.md) and a session of [Breathe](../architecture/breathing.md), its buttons and pages, and the side key, the crown and a pull down that end it, with what is under it as it was; the parts of Steps by the crown, also with a week made up; 24 s of a session with each pulse of its rhythm; the [reminder to get up and the step goal](../architecture/alerts.md) in the dark, gone by themselves; and Settings' pages for Do Not Disturb, the display, vibration, and health with the reminder, with those under them. No missing glyph, no page that does not open, the staging peak of each language in the log, and the settings put back. It takes 2 min 40 s |
| `daily_speed` | The [performance budgets](../architecture/performance.md#budgets) for the same pages, with `-DCONFIG_JANUS_GUI_PROFILE=y`: the control center within 100 ms of the side key over the face, the launcher and a session of Breathe, also in the middle of a breath; its sheet, the content of Steps under a finger and the crown, and Breathe's flower at the pace of the launcher's grid; and the center drawn up by a quick finger that is first seen 45 px above the edge, in sight within 120 ms and under the finger within 240, with both times and the distance in the line |
| `early_light` | The panel's [power before the light](../architecture/power-management.md#power-before-the-light): 100 turns of the wrist that come to nothing, one without an end, and raises with and without a turn before them, with the time from each to its first frame. An arm that is put back ends each of these looks, but not one at a watch that was used |
| `launcher_settings` | Settings [opened from the launcher](../architecture/system-surfaces.md#watch-test) by a tap, the watch face by the crown, and both left by crown presses, with the icon of the one that was left in the middle |
| `music` | [Now Playing](../architecture/now-playing.md) with the table in the phone's place, in an image without `companion.conf`: the sign on the face, the page by it and both ways back, a title that runs, the control center over that, the volume, a pause, the next track twice, the second one Chinese unless `JANUS_RAM_IMAGE_SKIP_FONTS` leaves its font out, and the page from the launcher. The log has how long each cover took from its bytes to the page and, with `-DCONFIG_JANUS_GUI_PROFILE=y`, the pace of the running title |
| `page_close` | `hello3`'s second page [closed](../architecture/system-surfaces.md#watch-test) by its back button and by an edge swipe, and the system notice, replaced, tapped through, and gone by itself and with the panel |
| `settings_about` | Settings' [About page](../architecture/system-surfaces.md#watch-test) against the watch's topics, its scroll indicator after a detent and gone 1.5 s later, its list past its end by the crown and back at it, and General and the root by their chevrons, whose list is where it was |
| `settings_datetime` | Settings' [pages for a new date and a new time](../architecture/system-surfaces.md#watch-test) on the watch's clock, each of their five fields chosen by a tap and turned by the crown, the day kept within its month, and the edit dropped by Cancel, the chevron, an edge swipe and a crown press |
| `settings_language` | Chinese chosen on Settings' [Language page](../architecture/system-surfaces.md#watch-test) and English again, the page, General and the root under it, the launcher and the face following in place, `hello0` on the strip in the language's fonts, no missing glyph, and the language found set again |
| `settings_quiet` | Settings' [Do Not Disturb page](../architecture/system-surfaces.md#watch-test): an hour chosen and turned off, the period on and off, and an end of it turned and dropped, each against the quiet service and the setting |
| `settings_time_set` | [Set](#a-table-that-sets-the-clock) on those two pages: an hour on and then a day, each read back from the RTC, and the clock put right; without a correction, a reading of the RTC alone |
| `touches` | [Touches as fingers and sleepers make them](../architecture/system-surfaces.md#watch-test): a contact that stays on the face, which must not keep the panel lit nor open anything after it, and taps that roll, last, or land beside a row of Settings' root and of General, in the corner of the screen or under a title |
| `launcher_preview` | The [launcher's preview](../architecture/window-management.md): the crown opens the launcher and turns into the face, slowly and quickly, after a rest and while the launcher still opens, and each time the face's picture shows before the face is entered; the same into Settings |
| `ui_speed` | The [performance budgets](../architecture/performance.md#budgets), with `-DCONFIG_JANUS_GUI_PROFILE=y`: the launcher's grid dragged as the reference, a list of Settings dragged at its pace, and pages of Settings, General and those over it, opened for the first time, again, and by a tap while the one before still slides away |
| `system_text` | The face, the launcher, Settings, General and About in Chinese and in English again on the [image's volume](ram-image.md#the-volume): translated, no missing glyph, body lines 34 px high, and the staging peak in the log |

Configuration rejects a name without a table and lists the tables. It
also rejects another board, `JANUS_TEST_RAM_HAPTICS` in the same image, a
missing `gpio-erm` motor, crown or touch device, a screen timeout of 0,
with which the port sends WM no crown event, a haptics profile other
than 20, 40 and 60 ms, and log settings that would drop its info lines.
Boot it from RAM with the watch idle, on and on a normal battery
reading, and leave it untouched while it runs, lying still: a table such
as `page_close` waits for the panel to turn off by itself, at the
configured screen timeout, as the volatile user volume's settings have
it. The run starts 5 s after the root and ends with one
`<test name>: pass:` or `<test name>: FAIL:` line, such as
`crown pages test: pass:`. The `window` lines before it give each event,
its result, the active target and value, the pulses that started, and
what else the table checks, such as the destination in front or the
launcher's viewport. A build or a QEMU run is not a measurement.
With `-DCONFIG_JANUS_GUI_PROFILE=y` a second line gives the frames drawn
in the window: how long they took to draw and how far apart they were,
median, p95 and worst, in microseconds. A `speed` line before it gives the
time to the first motion and the share of the panel's scans that got a
frame, `files` and `steps` what the pages opened meanwhile cost the file
worker and the GUI's queued steps, with how long they waited. Only
`respond_ms` and `pace_as` of a step judge its speed. Compare the rest
with the same table's on another image.

A board without a panel, a touch controller or a battery runs the tables too:
the firmware draws every frame, takes the runner's touches and has its motor's
output timed. It draws into a whole frame, as on a watch and as fast. There a
frame counts as shown once it is drawn, so that a speed has neither the transfer
to a panel nor the wait for its scan in it. `early_light` alone needs the panel,
whose power it follows.

An image from RAM has its files there, and 1.8 MB less in its heap than an installed
one. The tests' images get 0.5 MB of that back from LVGL's pool
([watch_test.conf](../../tests/support/watch_test.conf)). What lacks is room for the
[pictures drawn ahead](../architecture/graphics.md#pages-at-rest) of a motion, so a
speed is that of a watch with a large application open: a first motion may come some
tens of milliseconds later than on an installed image, never sooner.

#### A finger of one's own

A table's finger does what its author thinks a finger does. What one on a wrist does
`-DCONFIG_JANUS_GESTURE_LOG=y` shows, in any image, from RAM too: each press is printed 0.7 s after it
is over, or as the next one begins, when it can hold up nothing any more
(`CONFIG_JANUS_GESTURE_RECORD`, [record.c](../../gui/gesture/record.c)).

```
press 3: 0:205,449 11:206,439 21:207,429 31:209,419 41:210,409 51:211,399 71:214,379 81:214,369
...
press 3: up at 12: later; up again at 65: follows; let go at 310, 300 px on at 1000 px/s: goes all the way; lifted at 310
press 3: moved at 66, a frame had it at 74, under the finger at 170
```

All times are in ms from when the finger went down. First come the points as the touch input made
them, `ms:x,y`. Then what the finger asked for and when: which way, on trial or not, and whether
somebody had something to follow it, was still making that ready or wanted none of it. The last
line says when something moved first, when a frame with that was drawn, and when it was under the
finger. Look at how far from the edge the first point is, how much the way goes aside, and how long
it is from there to the second line's `follows`. 64 KB of the retained log hold some 60 presses.

#### Speed tables from the flash

A RAM image has its fonts and pages in RAM, so its speeds say nothing of what a page
reads. `ui_speed` and `daily_speed` also go into an image to install, which has them in
the flash and the memory of any other:

```sh
west build -b hk10promax/sf32lb525uc6/plus -d build/speed main -- \
    -DJANUS_TEST_RAM_STEPS=ui_speed -DJANUS_TEST_STEPS_INSTALLED=ON \
    -DJANUS_TEST_STEPS_LANGUAGE=zh \
    -DCONFIG_JANUS_TEST_APPS=y -DCONFIG_JANUS_GUI_PROFILE=y
node tools/webota/mkpkg.mjs --hcpu build/speed/zephyr/zephyr.bin \
    --res build/speed/sys.img --model hk10promaxplus -o speed.zip
```

Such an image is for the bench. It keeps its version number, is never published, and runs its table
after each start until another one is installed. `JANUS_TEST_STEPS_LANGUAGE`, `en` or `zh`, works
in a RAM image too: the runner sets the language as Settings does, waits 5 s, logs `ui speed
test: in zh, its files from the flash`, and puts the language back at the end. Without the option
the table runs in the language the watch is set to, and `ui_speed` expects English titles.
Look for the `speed` lines, the time to the first motion against its budget, and `files`,
how long the file worker took for the pages meanwhile. Two builds that differ in one
commit compare what it changed.

The runner, [watch_steps.c](../../tests/support/watch_steps.c), sends
each step's event through the watch's crown, buttons and touch panel, or
runs the table's action on the gui thread, and judges each window as
[watch_steps.h](../../tests/support/watch_steps.h) describes. A turn is a number
of contacts sent at once, `WS_DETENTS()` for a list and `WS_OPTIONS()` for a
`Picker`. Its window closes once what it moves is at rest. Where it is long enough
for several pulses `ws_step::several` asks for one at least, the last as named. The
pulses of a rhythm that the haptics service plays by itself are counted apart,
`ws_step::score`. `WS_SIDE_PRESS` presses the side key, and while the control center
is up the page shown is the one of its own screen. A run that takes over 2 min says
so in `ws_test::total_ms`. No
table starts on QEMU, where the configuration rejects them: after changing how
something moves, send the same contacts there with `x crown phase` and compare. A module
adds its watch test as one file, `tests/support/steps/<name>.c`, that
defines `ws_table`, and a row in the table above. Neither `main/` file
changes. A table that changes what outlives the run puts it back in
`ws_test::finish`, which the runner calls however the run ends, a window
that stops it included. Extend the runner only with a field that the
header documents and that leaves the existing tables' windows and lines
unchanged.

#### A table that sets the clock

`settings_time_set` is the one table that writes something the watch keeps
after a RAM boot, its real-time clock. It puts the clock on the host's time
as the run ends, whatever the windows found. The image cannot ask the host,
so it is told how far the watch's clock is off, in two builds:

```sh
west build -p -b hk10promax/sf32lb525uc6/plus -d build/time-read main -- \
    -DJANUS_RAM_IMAGE=ON -DJANUS_TEST_RAM_STEPS=settings_time_set
west build -p -b hk10promax/sf32lb525uc6/plus -d build/time-set main -- \
    -DJANUS_RAM_IMAGE=ON -DJANUS_TEST_RAM_STEPS=settings_time_set \
    -DJANUS_TEST_RTC_CORRECTION=<seconds>
```

The first sets nothing. It logs a reading of the RTC as a second begins,
`found: the RTC at <epoch>, uptime <ms> ms`. The correction is the host's
time at that uptime less that epoch, negative for a watch that is ahead.
The second image logs the correction and a reading of its own, runs the
steps, and then sets the clock with `time/set` to that reading, the uptime
since and the correction. It reads the RTC again, which must be within 1 s
of that, tries up to three times, and logs the last reading, `put right:
the RTC at <epoch>, uptime <ms> ms`, to compare with the host's clock.

The image refuses to start when its first reading, corrected, is not within
a day after it was configured, as with the wrong sign or for a clock set
since the correction was measured. Configure it again for each measurement.
If the watch resets between Set and the end of the run, it is on the test's
time and the correction no longer holds: measure again with the first
image, then build and run the second with the new correction.

## Verify low-power timing

`tests/low_power_timer` runs the same count conversion and key suppression
helpers on QEMU. It covers early wakes, fractional carry, wrap
and invalid measurements. QEMU does not model the watch oscillators.
On hardware, compare the [power report](../architecture/power-management.md)
with an independent clock across a disconnected dark interval. Record
the timer source and measured rate, both physical buttons, timed wakes,
first frames and resets. Check that a held waking key produces no second
action and that a subsequent press works. Keep connection state and the
display policy fixed when comparing runs.

`tests/crown` also holds the system work queue across a 100 ms press
on each of two opposite-polarity inputs. Check that each press wakes
exactly once even if debounce misses the pulse. Release must clear the
held state and the next ordinary press must reach Zephyr input. Test on
hardware after extended stillness with the watch resting flat. Compare
GPIO edges, input delivery, wake acceptance and display completion.

`tests/sim_keys` checks the hand of the simulator, `ports/mps2/keys.c`, which moves those pins for
the bridge's lines. It lets a key go, and turns the crown on, at each instruction around the tick in
which the pin changes for the line before: a tap stays one press and one release, and the crown's
contacts keep their time.

The `tests/rtc_sf32lb` fixture runs the Zephyr RTC driver on QEMU
with RAM in place of peripheral registers. Run it with and without
calibration. It checks the never-set timestamp, BCD conversion, all
256 subsecond values, bounded synchronization and fractional dividers,
an oscillator at the slowest rate the watch accepts and, with
calibration, a CPU clock that is raised while the driver waits.
It also exercises all 255 negative remainders during a phase correction,
minute and date boundaries, malformed samples and a second calibration
request before the correction completes. A calibration must write back the
time of the system mirror while the direct registers hold an older one.
The fixture cannot show whether the hardware accepted a new divider.
On a watch, check the calendar against elapsed time before, across and
after a screen-off transition. Check the subsecond phase at that
transition and the next two minute publications. Repeat after a restart
without setting the date again.

The `tests/adc_sf32lb` fixture runs the Zephyr ADC driver the same way.
It checks that threads below the reader's run while the reference returns,
that a channel is read right after it, and that conversions which never
end hold the reader up for a bounded time. On a watch, check that the
first conversion after a pause agrees with the later ones.

The `tests/i2c_sf32lb` fixture runs the Zephyr I2C driver on a bus that
is there edge by edge, with a chip that keeps its place in a byte as the
Max+'s accelerometer does. It cuts a read in each of the nine places of
a byte and in each acknowledge, and checks that the recovery gives the
clocks the chip needs and no other, ends with a STOP, takes a bounded time
on lines that stay down, and leaves the controller able to read. A second
controller without the pins keeps the unit's own bus reset. Whether the
real chip and pins do the same only a board can say.

The `tests/power_policy` fixture compiles the decision rules against
`janus_power` without Zephyr or SoC include directories. A separate file
exercises Zephyr latency requests and CPUFreq with synthetic state IDs.
Run both parts on the MPS2 Cortex-M33 and the TI LM3S6965 Cortex-M3.
The second target needs only the standard QEMU Arm executable. It has
no JanusOS board port and runs no watch application.

```sh
west twister -T tests/power_policy -p mps2/an521/cpu0/janus -p qemu_cortex_m3 -A boards
```

`tests/low_power_timer` exercises the four operating points on QEMU with
valid and invalid factory trims. The watch's `janus_sleep_layout` test checks
both stack paths, timing tables and external pointers when DVFS is enabled.
These checks cannot establish voltage, clock stability or PSRAM integrity
on hardware. Exercise all twelve directed changes on the board, including
both D-state transitions. Read back the dividers, PLL locks and supply
bank, verify uncached data, and compare uptime with the always-on counter.
Repeat across wake, sensor traffic, radio activity and panel resume.
A declined request must leave the previous state usable.

On a watch with four points, build two RAM images from the same tree.
Enable `CONFIG_JANUS_LAUNCHER_REPLAY`, `CONFIG_JANUS_REPLAY_CADENCE` and
`CONFIG_JANUS_POWER_STATS` on both. Turn off `CONFIG_JANUS_CPU_GOVERNOR`
on the control only. Keep the same board, assets, power source and
brightness. The measured windows send crown, button and touch events
through the same Zephyr input queue used by the hardware. This includes
the full lower-button hold. Separate pointer down and up by at least
65 ms. Interrupt the first launch 85 ms after release. Once the pan has
finished, reversing the launch keeps the app centered. Before measuring
a second launch, use a crown press if needed to restore the initial
viewport. Exclude this setup from the measured launch. Time the power menu from the hold deadline.
Keep the resource editor disabled. Direct navigation calls would bypass
the interactive performance request.
Disconnect after RAM startup. After the display test ends, read the
retained log for that session and save the `power rates` report.

```sh
python3 tests/scripts/cpu_cadence.py fixed.log adaptive.log > intervals.csv
```

To locate a missed frame, enable `CONFIG_JANUS_REPLAY_BUDGET` on both
images. Keep the retained log large enough for all four rounds. Export
per-window totals with the same reader.

```sh
python3 tests/scripts/cpu_cadence.py --budget fixed.log adaptive.log > stages.csv
```

Times use microseconds. The render span includes the wait for a previous
buffer. The display worker can transfer that buffer while the GUI draws.
Device, composition and deferred stages overlap. Inspect each total in
its own window and compare it with the render and scan counts. Never
add overlapping stages to estimate latency. The last column is the worst
late GUI turn. Other time columns are totals within the window.

Each capture must have four complete rounds and no replay failures.
Rounds zero and three use software drawing. Rounds one and two allow
hardware. The script pools scan-start intervals only within each scene
and policy. It counts only the scene's motion. The motion ends on a GUI
turn with no transition or LVGL animation running, the launcher not
animating and its grid still. If something redraws after that, such as a
face's seconds, the replay logs `motion` with the number of scans and
frames before that redraw. The script drops the intervals from there on
and keeps the raw `scan` records. Older captures have no `motion`
records and keep every interval.
FPS is the number of intervals divided by their elapsed time.
Percentiles use nearest ranks. Input latency is the maximum measured
time to the first completed display write. A missing input window has no
duration. Opening and closing the power menu need a single redraw.
Require an input latency and a frame in each window and leave FPS empty
for those two operations. Memory columns are the largest observed heap use and lowest
LVGL free space at the measurement boundaries. Record individual runs,
including incomplete attempts. A live log subscriber can change both
clock demand and frame timing.

The watch's `janus_idle_clocks` case checks that a timer-only build with statistics still links the
downshift and clock accounting paths without the SRAM sleep code.
`tests/display_pm`, `tests/crown`
and `tests/touch_wake` check device ordering, recovery and the two touch
policies. The Janus MPS2 variant routes both switch aliases to the emulated
GPIO controller. The crown test checks that each button still reports press
and release through Zephyr input while the encoder is suspended.
`tests/gauge_pm` counts ADC transitions under the composite
gauge, including an interrupted conversion and a failed resume. Check
the real reference and pad states separately on hardware. Confirm that
UART output and the first rotation after wake still work.
`tests/haptics_pm` checks that the vibration motor keeps the watch out of
retained idle while it runs, and at no other time.

The watchdog tests cover a software deadline, a driver that refuses
an extended timeout and a stalled client after an idle wait. Check
`janus.services.minute_power` with a missing RTC publication and a
charger edge, and `janus.services.dark_power` and
`janus.services.dark_smooth` for the longer period in the dark and what ends
it. Compare `power schedule` and `power supervisor` in the
same session. Several requests can share one interrupt or one reading.

With power statistics enabled, save a `power` summary after blanking and
another after at least two watchdog timeouts without display activity.
Disconnect between requests. Verify a stable session, timer expiry and bounded
waits with the configuration from the same build.

```sh
python3 tests/scripts/power_idle.py build/watch/zephyr/.config before.txt after.txt
```

### Script time

A bridge script goes by the board's clock, not the host's, so it does the
same on a busy host as on an idle one. The bridge starts QEMU with
`-icount shift=2,sleep=off`: each instruction takes 4 ns of the board's time,
about the pace of the watch's CPU, and time the board sleeps is skipped. The
board asks for the script's next line when one is due and reads the answer
through semihosting. No instruction runs while it waits for that answer, or
for the bridge to copy a frame, so a slow host costs the board no time.
See [screen_link.h](../../ports/mps2/screen_link.h). `--shift N` has an instruction take 2^N ns
instead, for a test in which it matters that drawing takes time.

- `wait MS` and the limit of `until MS TEXT` are milliseconds of the board's
  uptime. A `wait` counts from the turn of the GUI loop that took the line
  before it, and ends at the first turn after `MS`.
- Each command takes one turn of the GUI loop. Points that follow each other
  go in together, and LVGL reads them before the next command runs.
- `until` sees the console from the line before it in the script on. An
  `until` right after another one looks at the lines after the match.
- A command that prints its reply has printed all of it before the board asks
  for the next line. Wait for the reply's last line with `until`, such as
  `until 3000 pm: depth` after `x wm`; `x tree` has none and needs no wait. A
  `wait` is for a gesture, or for a motion whose end the board does not print.
- `shot` saves the last whole frame while the board stands still.
- `{w}` and `{h}` in a line are the screen's size, and `{w-64}`, `{w/2+133}` or
  `{w*220+512/1024}` what is worked out from it, one step after another from the
  left. Name a place so that goes by the right or the bottom edge or by the
  middle, in an `until` line too. In the checks of the CTests `screen_w` and
  `screen_h` are the same ([the ULTRA3's screen](#the-ultra3s-screen)).

`--shot FILE` runs without a script and saves the first frame the board
stays still on. It also prints the most lit pixels any whole frame had until
then, which shows a light frame that is gone before the shot. `qemu_hello`
fails on one between the start and the watch face.

Two runs of one build from the same flash file print the same console output
with the same times and save the same frames. A difference between them is a
bug in the firmware or in the bridge. A changed firmware executes other instructions, so its
frames can end a few milliseconds earlier or later. Keep a margin around a
fixed `wait`, or wait for a console line that the guest prints once it has
drawn the state to capture.

A script still fails when the firmware is wrong. An expected line that does
not come fails `until` at its limit on the board's clock. A board that hangs
and sends the bridge nothing for 45 s of the host's time ends the run, and
CTest's `TIMEOUT` bounds the whole test.

`--host-clock` runs a script as [the page](#the-simulators-page) runs, on the host's clock and
over the UART. `qemu_host_clock` uses it, so that this way stays tested. A busy
host costs the board time there, and the script may start before the first page
is up, so do not use it for a test that depends on either.
`qemu_clock_rate` compares the board's uptime with the 100 Hz counter of the
machine, both in one run by the board's clock.

`x launcher at <zoom>` prints the viewport after it has drawn the first frame
at that zoom or more with a preview, and `x launcher viewport` reports a
settled grid.

`x crown press`, `x crown <detents>` and `x crown phase <contacts>` send the
event through `wm_input()` as the port does. The guest echoes the layer on
top and whether it took the event, such as `crown press: root taken` or
`crown turn -2 -8: power ignored`. Scripts wait for that line, and the CTest
checks match it to verify which layer owned each press and turn. A turn that
[waits or belongs to a press](../architecture/input.md#a-turn-that-belongs-to-a-press)
is `ignored` too: less than a detent, `x crown phase 1` to `3`, from rest or
around a press. `x crown press` lets the key go at once. `x crown down` sends the
same press and keeps the key down until `x crown up`, for the contacts a finger
makes meanwhile.

### The ULTRA3's screen

The HK10 ULTRA3's screen is 412x496 and takes only areas on multiples of 4
pixels. The other watches' is 410x494 and takes them on 2, and the simulator's is
as large and takes any. It is the node `sim_panel` of
[the board](../../boards/janus/mps2/mps2_an521_cpu0_janus.dts), and
[mps2_ultra3.overlay](../../main/boards/mps2_ultra3.overlay) gives that the
ULTRA3's size and alignment, in any build of JanusOS for QEMU and together with
what else one is built with:

```sh
west build -b mps2/an521/cpu0/janus -d build/ultra3 main -- \
  -DEXTRA_DTC_OVERLAY_FILE=$PWD/main/boards/mps2_ultra3.overlay
ctest --test-dir build/ultra3 --output-on-failure
west build -d build/ultra3 -t serve
```

All of JanusOS's CTests pass at both sizes, those with the
[tests' applications](#the-tests-applications) too. This runs the two builds and
their tests, beside whatever else runs, and CI has it as a job:

```sh
tests/run.sh --ultra3
.github/ci.sh qemu main-ultra3
```

On ten processors it takes 4 minutes, one of them for the tests. Without the
option `tests/run.sh` leaves it out.

An area that is not on the panel's multiple never gets to the screen. The port
says so, `is not on 4 pixels`, and that line fails whatever CTest it comes in.
The simulator rounds areas with the function the watches do it with,
`screen_align()`. What the ULTRA3 itself has is in
[its devicetree](../../boards/hk/hk10promax/hk10promax_sf32lb525uc6_ultra3.dts),
which no test in QEMU reads.

After a change of a page look at it at both sizes. At 410x494 a number that
should be half of the screen or all that is left of it looks right, and at
412x496 it is off by a pixel or leaves two at the bottom
([how to place things](../architecture/ui-format.md#values-and-interactions)).

### The tests' applications

The firmware on QEMU is what a watch gets: the watch face alone on the strip, and
Settings beside it in the launcher. Most scripts run on it, and
`qemu_smoke` checks that nothing else is there. What only an application
shows needs a build of its own, whose catalog has the applications of
[tests/apps](../../tests/apps/builtin.c) in place of the firmware's:

```sh
west build -b mps2/an521/cpu0/janus -d build/apps main -- -DCONFIG_JANUS_TEST_APPS=y
ctest --test-dir build/apps --output-on-failure
```

Each has a counter, sent by its thread, and a second page; `hello3` has crown
targets, and a third page with pickers. Two more, which are unavailable, make
the launcher's grid one that is panned. The build has the scripts of
[mps2_app_tests.cmake](../../tests/scripts/mps2_app_tests.cmake) and not those of the
plain one: `edge_back`, `crown_pages`, `page_close`, `page_motion`,
`strip_language`, `control_app` and the launcher's with a grid that has somewhere to
move to. A [release](release.md) refuses an option with TEST in its name.
The Twister suites `app` and `wm` have these applications too.

`crown_pages` swipes to `hello3`, whose pages declare crown
targets, and checks that its home page and its second page take a turn
while the face leaves one. It then turns the crown on the launcher.
The CTest wrapper checks the acknowledgement and any simulated motor start
between consecutive markers. The first half-turn waits, and only the second
completes a detent. A single turn spanning several detents still produces one pulse. The first
blocked turn produces an edge and the repeat stays silent.

`page_close` opens `hello3`'s second page and taps its back button, which
has `close="true"`. The CTest checks `pm: close` with the page's file and
the root's layer alone on top afterwards. The script then shows a system
notice with `x notice @settings.title`. It holds the GUI clock to save
`page_close_notice.png` and checks `notice: gone` once the clock runs on.

Hold the GUI clock to capture a frame inside an animation. In the JanusOS
QEMU image, LVGL's tick comes from a test clock. It follows the kernel's
uptime until a script holds it. Everything that runs on that tick stops with
it: LVGL timers and animations, the launcher's motion and the GUI loop's
frame budget. Services, the resource worker and real-time retries keep the
kernel's time.

- `x clock hold` stops the clock where it is, restarts the period of every
  LVGL timer from there and prints `clock held`. While the clock is held the
  GUI thread only reads the bridge's lines and runs their commands. Deferred
  work, service deliveries and drawing wait for the next step, so what
  follows the hold depends on the commands and not on how long they took to
  arrive.
- `x clock step <ms>` advances a held clock by 1 to 10000 ms, one
  millisecond per GUI loop turn, so each timer runs at the clock values it
  would see in real time. Before each millisecond the GUI thread waits for
  the resource worker to finish the work it was given, so a page or a glyph
  arrives at the same clock value in every run. At the target the guest
  draws what is invalid and prints `clock stepped <ms>` once the host has
  the frame. If the worker does not finish within 3 s of uptime, the
  guest prints `clock: staging did not settle` and ends the step there.
  A staging retry after a failed work allocation keeps the uptime.
- `x clock redraw` draws the whole screen again at the held time and prints
  `clock redrawn` once the host has the frame.
- `x clock run` lets the clock go on from the held value and prints
  `clock running`. Time spent held does not count, so an animation resumes
  where it stopped, and a touch counts from when it came.
- `x clock` alone prints `clock held at <ms>` or `clock running at <ms>`,
  the clock's time since the last hold, or `clock running` before the first.

`qemu_gui_clock` checks these replies and the pause of the GUI thread: a
charger plugged in while the clock is held closes the battery panel only at
the next step. Once the clock runs again, a short touch on the face must do
nothing and one of 700 ms must open the picker.

Start the motion to capture after the hold. A motion already under way
when the clock stops is caught at a point that varies between builds. Send
nothing else between `x clock step` and its reply. A command read during a
step runs at a clock value that varies between builds. Do not touch the screen
while the clock is held.

The launcher interruption test opens the launcher, holds the clock and sends
`x launcher reverse`. That command turns the crown and schedules a reverse
turn a few frames into the opening. The script steps into the
reversal and takes `launcher_interrupt_face_offscreen.png`. It redraws for
`launcher_interrupt_face_redrawn.png`, which CTest compares with the first
frame, then steps 40 ms for `launcher_interrupt_home_closing.png`. After
more than 1.4 s of uptime it runs the clock, and `x clock` must report
less than a second since the hold. Both frames are identical in every run.
For repeated JBM transfer tests, run CTest
anew for each iteration so the fixture recreates the flash image.

The Settings launcher test, `qemu_launcher_settings`, opens Settings, the system
surface, twice by a tap on its icon beside the watch face's. Each time `x wm`
must show `preferences` in front and `x tree` its translated title, and a crown
press must return to the launcher with its icon in the middle.
`qemu_launcher_settings_again` compares the two redrawn launcher frames,
`launcher_settings_tapped.png` and `launcher_settings_again.png`.
`qemu_launcher_pair` checks what a [grid that is seen
whole](../architecture/window-management.md#the-grid-of-the-launcher) does: a
drag, a turn of the crown that opens nothing and a tap taken back during its
slide each leave it where it was, which three tests compare by pixels, and one
press or a whole turn opens the watch face from rest, from an overview and under
a finger.

`qemu_launcher_rest` has the icon of the application that was left in the
middle. It opens one from the rim of the grid, the same one from the middle and
a second one. The frame right after a page has closed must be the one that is
there a second later. A drag, a turn taken back and a whole turn work from
there, one press opens the watch face from there, and from that the launcher
opens as at first. `qemu_launcher_rest_left` and its like compare the frames. It
runs in both builds: the plain one's grid is seen whole, that of the [tests'
applications](#the-tests-applications) is panned. Run it on both sizes of screen
after a change to the grid.

The `wm` Twister suite covers the same destination rules without QEMU's bridge:
catalog validation, cell placement, letter tiles and the app manager's rows for
a surface, through a test surface that can refuse to enter. It also changes the
language under an open launcher, whose cached letter must be the new title's;
`qemu_launcher_standby` changes it with the launcher closed, whose kept picture
must go. Its `janus.wm.turn` configuration has a watch face and a display that
keeps LVGL waiting as long as the watch's. It turns the crown on the launcher at
several paces and checks in every frame that the page to open is there, up to
date, and grows without a jump. It leaves applications of a grid that is panned
and of one that is seen whole, and checks in every frame that the page closes
into its icon in the middle and that the grid does not move after it. The
configuration with the control center opens the face picker, too: a name must
not show before all its glyphs are there, a scroll must not begin the next card
anew, and from the second opening on no card may be black.

`qemu_breathe` runs the sessions of [Breathe](../architecture/breathing.md).
The crown sets two minutes, and the session's shots must have as many lit
pixels as the flower has at that moment. The screen is dark for two breaths,
in which the motor goes on, and lights on the breath that is felt. A touch
offers End, a crown press leaves, and no pulse may follow. A second session
is over in the dark, and the page says so when it is lit. A session goes by
the uptime, so its frames cannot be held: they are saved as `breathe_*.png`,
in both languages, and compared with nothing. As scripts darken the watch by
`system/screen` alone, the GUI's loop goes on there. That nothing of it runs
in the dark is up to the `wm` suite.

`qemu_breathe_among` has an alert, a phone's question, the power menu and the
battery's panels come over a session, which goes on, on a screen that would go
dark by itself.
With a critical battery it must, and the motor be silent for more than a breath,
as after a restart in the middle of a session.

`qemu_settings_about` opens Settings, which must send exactly one
`system/storage_refresh`, turns the root to its end, and opens General and then
About, whose labels must show what `system/device` and `system/storage` hold.
The crown moves the list with a `detent` and takes it past its end with an
`edge`, from where it comes back. The screen goes off and on through
`system/screen`, and the language changes to Chinese and back, with the page
left open. About is closed by its chevron, by an edge swipe and by a crown
press to the launcher. Each page is saved in both languages with the GUI clock
held, as `settings_root_*.png`, `settings_general_*.png` and
`settings_about_*.png`, and the frames are identical in every run of a build
within the first minute of the board's clock. About's frames come once its
scroll indicator has faded, except `settings_about_indicator.png`, which shows
it after the crown's turn has moved the list. `qemu_settings_about_woken`
compares the end of the list before the screen went off and after it came on,
and `qemu_settings_about_back` the root, turned to its end, before General was
opened and after it, and `qemu_settings_about_general` General before and after
About. The `wm` suite runs the controller and the same pages without the
bridge.

`qemu_settings_press` presses the crown on the About page as a finger does,
with contacts before the press, while the key is down and after it, placed
with the GUI clock held. `qemu_settings_press_before` compares the page with
two contacts just before the press with the page at rest, and
`qemu_settings_press_finger` the launcher after that press with the launcher
after one without a contact. A lone contact without a press must move the list
by a quarter of its step: nothing at first (`qemu_settings_press_waiting`),
then 14 px in `x tree`, and back (`qemu_settings_press_returned`). The frames
are `settings_press_*.png`.

`qemu_settings_datetime` sets the board's clock with `time/set_local`, takes
the phone away that the board makes up (`x dc set phone/link state=1`), and
opens Settings' Date & Time page from General. The page must have the date and the time
as the clock goes over midnight into a new year, and no switch. Each has a
page of its own, where the script reads `preferences/edit` after each step:
the clock goes on under the page; the crown turns the day, the month and the
year, the last two after a tap, from January 31 to February 29 and 28, then
the hour and the minute, each turn with a `detent`; the clock is set again and
the changed edit stays. The pages are left by Cancel, Set, the chevron, an edge
swipe and a crown press, and must show the clock's time each time they open;
`time/clock` is read after Set, which sets it. The pages are saved in both
languages, with another field chosen and with the day clamped, as
`settings_datetime_*.png`, `settings_date_*.png` and `settings_time_*.png`, and
`qemu_settings_datetime_back` compares the first frame with the last. All
five fields, both of their ends and a finger's drag are the `wm` suite's.

`qemu_settings_time_set` sets the clock from those pages and reads
`time/clock` after each Set: December 31, 23:59, and a minute later the
new year; February 29, set in the 45th second of a minute, which must go on;
September 30 from August 31, the day clamped by the
month; and July 17, 10:29, set in December, whose offset must be the
summer's and whose hour the one it was. Cancel after a turn, and Set without
one, must leave the clock as it was, in the middle of a minute. The notice
is saved in both languages as `settings_time_set_*.png`. A write that
fails, is not replied to or is replied to late is the `wm` suite's.

`qemu_settings_automatic` turns the switch on that page, with the phone the
board makes up: off by a tap on its row and on again by one on the switch, each
in `settings/time` as well, with the time set by hand in between. While it is on
the page has nothing below the line that says who sets the clock. The switch
turned on by a command, as from the phone, while a new time is being set must
close the page for that and drop the edit, and without a phone there is no
switch. The page is saved with the switch on and off, in both languages, as
`settings_automatic_*.png` and `settings_by_hand_*.png`. With a real phone the
same is `qemu_link_whole_automatic`'s ([a phone for QEMU](#a-phone-for-qemu)).

`qemu_settings_language` changes the language from Settings' Language
page, without the phone that the board makes up.
`x dc set preferences/ui callback=language user_data=ZZ` publishes
what a tap on a row of that code would; the settings service refuses a code
with capitals, so the notice must come and `settings/locale`, the labels
and the check mark, read as pixels, stay. A tap on the Chinese row changes
the page, General and the root under it in place, and one on the English row back:
`qemu_settings_language_back` compares the page with its first frame. The
script then goes in Chinese to the launcher and into Settings again, and
back to English from a page built in Chinese. It saves the page, General, the
root, the launcher and the notice as `settings_language_*.png`. Replies too late
or missing, and a second tap while a change waits, are the `wm` suite's.

`qemu_settings_language_phone` is the same page with that phone. The first row
is the phone's, and the only mark is on it, in `preferences/language` and as
pixels, until English is tapped, the language in use, and again after a tap on
the first row. Chinese, set by a command as the phone sets it, leaves the mark
there; a tap on Chinese moves it. Each step is in `settings/locale` as well, and
once the phone is forgotten the row is gone. The page is saved in both
languages, with the phone's language as `settings_language_phone_*.png` and with
a chosen one as `settings_language_chosen_*.png`. With a real phone the same is
`qemu_link_whole_language`'s ([a phone for QEMU](#a-phone-for-qemu)).

`qemu_settings_daily` changes something on each page of what is used from day
to day but Do Not Disturb, by the rows of the root, turned to its end, and of
Health: the brightness by two detents of the crown, raise to wake by its row,
the time-out by a choice; the motor off, after which a turn of the root's list
must ask for no pulse, and on again; the reminder to get up, its interval, and
an end of its period on the page for a time of the day. Each change is read
back from its `settings/` topic. The pages are saved as
`settings_root_end_*.png`, `settings_display_*.png`, `settings_timeout_en.png`,
`settings_vibration_*.png`, `settings_health_*.png`, `settings_sit_*.png`,
`settings_interval_en.png` and `settings_daytime_en.png`.

`qemu_settings_quiet` is the Do Not Disturb page with the quiet service, from
21:30 on: an hour, turned off again; the period from 22:00 to 7:00, whose night
takes the next hour over; its end turned to its beginning, which the page
refuses in its own words, and one hour further; Do Not Disturb off before the
night, which begins by itself as the clock goes over 22:00, off in it, and
until the period ends. `quiet/now` is read after each. The page is saved in
each of these states as `settings_quiet_*.png` and the refused end as
`settings_daytime_same_*.png`, in English with 24 hours and in Chinese with 12
or 24. What the rules do minute by minute is `tests/quiet`'s
([Do Not Disturb](../architecture/quiet.md#verification)); a setting that is
not known, not set, replied to late or not at all, every choice and every text
in both languages are the `wm` suite's.

`qemu_phone_panels` has the pretended phone ask whether it may connect, `x phone ask
NUMBER SECONDS`, and takes the question through each way it ends: a tap on either
button, the crown, the time, and the phone that goes, over the watch face and over the
open launcher. The other panels' topics it sets by hand: a yes that comes to nothing, a
search under a question and after it, and Settings' Phone page
through each state and with a phone that lacks something (`x dc set
phone/features ring=3 update=1`). It saves them in both languages as
`ask_*.png` and `phone_*.png`. What the panels and the page send, and the replies, are the
`wm` suite's. A phone that is really there is the job of the `companion` tests.

`qemu_phone_music` has what that phone plays, by the topics of [Now Playing](../architecture/now-playing.md)
alone: tracks with a drawn cover, commands, the line and the cover only while
`phone/music_follow` is on, and all of it gone with `x phone none`, `away` and `old`.

A destination that [needs the phone](../architecture/phone-features.md) is the
`wm` suite's (`test_need.c`): a surface and an application of the tests' own
with `.needs`, hidden from the launcher. The test is the phone and publishes
each value, while a page is being built, under a finger, under the pairing
panel and in the dark, and for more and less than the 10 s a phone may be gone.
In every frame it looks whether the box has one content, and whether the
destination runs if and only if that is its own.

`qemu_alerts` sets the events of the services by hand, `x dc set health/sat minutes=60`: an
alert closed by the crown and one by its button, one that comes with the light, two at once with a
phone's question between them, and one whose time runs out. It saves both pages in both languages
as `alert_*.png`.

`qemu_steps` opens [Steps](../architecture/steps.md) from the launcher, on a clock that nobody has set:
the pages for the hours and the days must say so. Then it walks a week in a few seconds: it sets the
clock to a day, has the simulated sensor count on by `x health`, and waits for the service, which reads
that every 5 s. The labels must say what was walked. The crown goes from page to page and back, a
detent each, and a finger the same way; at both ends nothing moves on. The screen goes off as a turn is
on its way and must come back to the page the turn leads to. The goal is reached with the page in
sight, below the alert that says so. `qemu_steps_*` compare the frames of a page that is reached again
with its first one. The shots are `steps_*.png`, some in Chinese and by the 12 hour clock, and one of
a watch that counts nothing.

`qemu_heart` opens the page of the [heart rate](../architecture/heart-rate.md#the-page) with the simulated
sensor on a pulse of a known rate (`x heart rate 54`), so nothing between the light and the picture is set by
hand. It waits for the rate, which takes 4 to 5 s, has two hours of a day measured, and goes through the three
parts. `qemu_heart_beat` wants two frames half a beat apart to differ, `qemu_heart_rest` the same two to
be equal off the arm (`x heart skin 0`). The light is off in the dark and as the page is left. At the end it turns the switch in Settings. The shots are `heart_*.png`.

`qemu_music` opens [Now Playing](../architecture/now-playing.md) by the sign on the watch face, with the
simulator's phone (`main/sim/fake_data.c`), which has a list of tracks: titles longer than their line, a
radio without an end, one without a cover and one whose cover is broken. It pauses, goes from track to
track, turns the volume down by the crown, and sets the states without a track by hand, `x dc set
phone/music state=1`, and titles in scripts the watch has no letters for. The phone goes away, `x phone
away`: the page says so itself for 10 s, then the [system's page](../architecture/phone-features.md) has
its place, also with `old` and `none`, until the phone is back. The page must close to the face, by the
crown and by a finger from the edge, and the sign must be gone while nothing plays. The shots are
`music_*.png`, in both languages. When the phone is asked for what, and what it answers, is the `wm`
suite's.

`qemu_page_motion` moves pages with a finger that goes by the board's clock, `x finger drag X0 Y0 X1
Y1 SPEED` and `x finger tap X Y MS`. The points of a script wait for the GUI loop, so a page that is
late looks as if it followed. This finger makes a point every 5 ms whatever the loop does, and [says
at the end](../../ports/mps2/finger.c) when the page first moved, how far, and how far behind the
finger it was. `page_motion.cmake` holds General and the three pages of Settings over it, a page of
`hello3` and the root strip, also from the part of the face that has the control center below, against the
same limits, dragged slowly, at 600 px/s and fast, and closed by a tap. It fails when a page is drawn as its slide starts, when it jumps after the finger,
or when what lies under the finger is drawn first. It runs with `--shift 4`, an instruction taking
four times as long as in the other tests, as drawing then takes about as long as on the watch. The
times compare one firmware with another and are no measurement of the watch.

`qemu_control_center` presses the side key with `x side press` over the face, the launcher, Settings,
Steps and a session of Breathe, draws the center up over the face with a finger, and goes through the
buttons of the
[control center](../architecture/control-center.md) with the simulator's services and a question over
it. Look at its shots `control_*.png` in the test directory, in English and Chinese.
`qemu_control_center_steps` compares the second page of Steps before and after. In the build with the
tests' applications `qemu_control_app` does so with `hello0`, by the key, the crown and a pull, and
with what the application has counted: one that starts over begins at 0. `x side down` and `x side
up` are the same press with time in between, as a finger has it. That the key leaves a question alone
is in `qemu_phone_panels`, `qemu_battery` and `qemu_power_menu`, for each.

`qemu_control_quiet` turns Do Not Disturb on
and off there with the service itself, without a period and with one, reads `quiet/now` after each
tap, and has a reminder held back.

`qemu_control_motion` runs as `qemu_page_motion` does, with `--shift 4`, and holds the time from such
a press to the sheet against a limit, and the frames of the sheet against the launcher's in the same
run, and those of the sheet a finger draws up over the face against a limit: `x finger none MS`
counts those of the next MS ms, whoever moves. What only calculates takes
longer in this test than on the watch, so its time to the sheet is an upper one. Four more fingers
draw it up as one on a wrist does, `x finger swipe X0 Y0 X1 Y1 SPEED EVERY LOSE BEND REST`: first seen
45 or 100 px above the edge, slow and quick, one of them going aside, with a point every 10 ms, each
sixth lost, and the way bent. In each frame the sheet's edge is held against where the finger is by
then. The line says when the sheet came into sight, how far apart the two were at first, at most, on
average and last, and since when no farther than the finger goes in two frames.

`qemu_strip_language` changes the language with `hello0` in the middle of
the strip, to Chinese and back, and then with the face there and `hello0`
beside it. `qemu_strip_language_middle` and `qemu_strip_language_beside`
compare its page with the frame from the start in English, and
`qemu_strip_language_zh` checks that the Chinese one differs. The frames
are `strip_language_*.png`. The `wm` suite (`test_language.c`) covers
what a frame cannot show: a page that stays under a finger, in a slide,
under another layer or when its successor cannot be built, a second
change, scroll position, crown target and memory.

The watch CTest `janus_sleep_layout` checks SRAM placement, the load
image, stack limits and linked calls. The extra `main_retention_checks`
build enables `CONFIG_JANUS_POWER_STATS`, `CONFIG_SF32LB52X_PM_STAMP`
and `CONFIG_SF32LB52X_PM_VERIFY_IMAGE` together. Check for three separate
data sections with cache-line ownership and an image comparison in SRAM
after the memory driver returns. A failed image comparison requests
reset before the regular stack can be used. Capture the next boot log
and reject the run if the session changed, even if counters are zero.

`tests/motion_power/` starts the accelerometer's driver on chips that answer 0, 4 and 8 ms after
their supply came on, or never, and on a bus that stays taken until it is recovered. Then it lets
the health service bring up a chip that comes after 2 s and one that never does.

`tests/heart_sensor/` runs the heart rate sensor's driver on an
[emulated chip](../../drivers/sensor/emul_bd1688.c) that takes the time the watch's does. The light grows by
one count a ms, so that each reading tells when it was taken. Every transfer of a start, a second and a stop
fails once, and every one of them for good. The thread is held up for 3 to 250 ms in each of the 25 readings,
and for 2.3 s. Transfers take as long as the watch's and nearly twice as long, and no reading may be lost for that. The
chip's clock is set from 94 to 125 %, and to 130 %, which has to end the measurement. It stops and suspends in each reading. After each of these both
lights have to be off, and no reading may stand in the place of another. It prints the transfers and the wake-ups of a
measurement, and has to count none without one. The variant `dark` has the part that JBM has.

`tests/heart/` has both chips on one emulated bus, with their drivers, the accelerometer's collector and the
[backend](../architecture/heart-rate.md#light-and-movement) that gives seconds of light and movement. Each
sample of the emulated accelerometer tells when it was taken, by a clock that is 2 % slow or fast in two of the
runs. In two more the transfers of both chips take time and hold each other up. The arm is still, the sensor fails or
falls silent, the accelerometer ends, and the one who measures is slow, and stops and starts from every thread.
`tests/heart_align/` has the alignment alone, with batches of 1 to 32 samples and clocks of up to 2 % apart.
`tools/webota/test/pulse-align.test.mjs` runs the same program on this machine.

When it is measured has its tests in `tests/services`. `test_measure.c` plays the rules by a table of scenes, a second
at a time and over a wrap of the uptime, and then 60 000 events in any order, in which there is never light without a
reason. `janus.services.heart` has the service on a watch with the sensor, which is a fake with a second every
second while its light is on: each thing that holds a measurement back or ends it, a sensor that does not begin and
one that ends, 10 000 events in any order, after each of which the light is off unless `health/hr_measure` says that it
measures, and a restart. It counts readings into quarters with an open page, an arm that moves and steps, over
midnight and with a clock that is set to and fro, and the resting rate of a day. `janus.services.heart_history`
does so with the log: before the clock is set, over two restarts, and with a clock that has lost its time. It counts
the appends: heart rates alone make none. `janus.services.heart_sim` has all of it from the light of the
[simulated sensor](../architecture/heart-rate.md#the-sensor) on, with its backend, the accelerometer and the pulse: four
rates on a page, no skin, a sensor that ends, and an hour on an arm and one on a table, of which it prints how long there
was light. In `janus.services` the firmware has all of it and does not find the sensor, and in
`janus.services.no_health_sensor` it is not built in.

`tests/heart_sim/` counts the beats that the [simulated sensor](../architecture/heart-rate.md#the-sensor) makes
at four rates, and puts a recording of light and movement in and gets it back, in real time and 20 times as
fast.

The motion tests run with and without power history. With history enabled
they check gesture timestamps across uptime wrap, an interrupted lower,
a stale FIFO pulse and an autonomous restart without a display wake.
Check the [wake timing records](../architecture/power-management.md#wake-timing)
after a physical button and wrist run. Count any missing observation
separately from a zero-millisecond interval.

The QEMU low-power timer tests also exercise the SoC's controller table
parser. Check read-only inspection, a missing wake request, a sleeping
domain, a running controller, unsupported silicon, conflicting values
and a full buffer. On the watch, preserve the initial tags and compare
the readback with the requested profile. An inaccessible table and
missing tags in a valid table are different results.

Verify physical retention separately by comparing deep entry and
pattern verification counts, reconnecting Bluetooth, checking touch
after wake and repeating both key paths. Use
a connected client to check the shallower fallback. When testing
`CONFIG_JANUS_WEBLINK_RETAINED_CONN`, first exchange traffic, leave the
same peer idle with subscriptions to log and live view disabled, and
exchange traffic again. Compare two `power link` snapshots. Require the
same peer count, increasing connected deep time, a retained interval of
at least 60000 microseconds, no unsafe entries or failed packets, and
matching requests and responses on the peer. The status request itself
revokes a grant. Repeat with a live view to check the shallow fallback.
Exercise controller and send stalls in the `bluetooth_pm` QEMU scenarios.
Record the log session before and after each test to detect watchdog resets. For a quiet,
disconnected run add `--deep` to the command above. It requires multiple
verified waits and at least 90% of elapsed time in recorded waits. Keep
the Bluetooth queries short compared with the test interval.

An active supervisor checks within the smaller of the normal client
deadline and half the hardware timeout. Once all clients are idle the
extended timeout permits checks up to half that timeout apart. The
offline checker uses the larger bound for the longest wait. Inspect
`power supervisor` to verify actual transitions and check an overdue
client separately with the watchdog QEMU case. For a D1 build,
`--deep` also requires at least two recorded D1 waits. Confirm S0/S1
calibration and ordinary retained sleep on the device before trying
D1. A successful build or a missing trim cannot demonstrate D1.

Use `--idle-hz 24000000` for the four-point Max+ governor. The checker
requires repeated D0 readback instead of the optional temporary D1 step
in this configuration. It rejects overlapping supply totals. For the
two-point policy add `--idle-hz 48000000` to check the measured CPU rate
and clock errors. It retains the deep sleep checks by default, including
transition times when the adaptive policy is enabled. A fixed threshold
build has no adaptive transition estimate.

Use `--shallow --idle-hz 48000000` when a connection constraint or a
timer-only build should prevent retention without preventing a downshift.
Use `--shallow` alone for the fixed-frequency control. Both require an
expiring one-shot, increasing idle counts and time, and no new retained
waits or memory checks. The shallow total includes ordinary idle hooks.
Pair this result with the link counters to establish connection continuity.
Battery history always requires deep sleep.

A status request can raise the rate before the reply. With event recording
enabled, append an `events` line and the CSV rows from `power events N` to
the end summary, after any battery rows. The checker accepts a measured
rate in that window, even when the reply shows a different current rate.
Use `power clocks` at both endpoints to compare residency.
Compare disconnected and connected waits. With event history enabled,
verify the high rate returns before the visible frame on both buttons.
Check that discovery works during slow advertising, the connection
survives blanking and advertising resumes after disconnect. Use a separate
quiet interval for standby measurements. Match initial battery voltage,
power source, display activity, radio connections and duration between runs.

### Continuous battery capture

Enable power statistics and history. Start with a stable reading on
battery power and a fully blank screen. Save the first `power` response
without the prompt. Disconnect, then allow at least two extra sample
periods beyond the desired interval. Do not poll during the run. On
reconnection save the end summary before enabling logs or waking the
screen. Append a line containing `samples`, all new CSV rows in order
from `power samples N`, and a line containing `events`. Here `N` starts
at the first summary's sample count. Stop before the end summary's count.
The start and end must use the same retained log session.

```sh
python3 tests/scripts/power_idle.py build/watch/zephyr/.config before.txt after.txt --history-seconds 28800
```

The check uses the first and last recorded battery samples in the window.
It requires contiguous sequence numbers, known offline status, valid
voltage and charge readings, uninterrupted dark residency, successful
retention checks and monotonic sleep counters. Check host time, peer
count, autonomous motion, key delivery and physical display behavior
separately. Voltage and indicated percentages do not measure current.
The synthetic cases in `tests/scripts/test_power_idle.py` cover rollover,
missing rows, source changes, interrupted sleep and timeout selection.

The Arm-only `tests/clock_rate` exercises Zephyr's SysTick rate-change
hook before and after the low word of the cycle count wraps. The driver
test restores the emulated clock rate while interrupts are locked. It
checks uptime continuity. A second case uses a zero-length companion
interval to check the counter while SysTick is disabled and immediately
after restart. It must never count the pre-sleep partial period twice. A third
masks interrupts for longer than the shortest reload and moves SysTick's second
wrap over a read of the clock, a few instructions at a time. The clock may lose
time there, but must never go back: the kernel takes a time before its last tick
for one 2^32 cycles ahead.
Verify the physical clock source and display
responsiveness separately on the watch.

## Focus a regression

After the quick builds, use CTest to inspect names and run matching cases.

```sh
ctest --test-dir build/qemu -N
ctest --test-dir build/qemu -R '^qemu_launcher$' --output-on-failure
```

For an API change add a case to the relevant Twister suite. For a gesture,
assert intermediate state and the final view in a [script](../../tests/scripts/).
For persistent state, exercise both clean and interrupted transitions and
isolate each test's storage. Preserve required CTest fixtures. Repeat the full
suite for changes crossing layers.

Review the [debugging guide](debugging.md) for evidence to collect on failures.

## History of steps and heart rates

The history of steps has its tests in `tests/services`. `test_history.c` checks the
arithmetic of buckets, a clock set forward and back, and the stored form without a
clock or flash, and the same of heart rates, with a clock that is set 5000 times, the resting
rate, a block from before there were any, and 20 000 broken ones. `test_activity.c` runs the service, and `janus.services.history` runs
it over a restart with the log on the simulated NAND.

## Phone companion

[`tests/companion`](../../tests/companion/) runs the [companion](../architecture/companion.md)
with the real data center and services against a phone in memory. No Bluetooth is
involved. [link.c](../../tests/companion/link.c) is the endpoint: it can lose the
connection after any packet, fill up, end by itself and forget its bonds.
[phone.c](../../tests/companion/phone.c) is the phone. It keeps the protocol's rules of
credit and reports a watch that does not.

| Group | What it covers |
| --- | --- |
| Vectors | Every packet and message of [`companion/vectors/`](../../companion/vectors/), which `gen_vectors.py` makes into C at build time, both ways where a vector has both |
| What the phone can do | The features that follow from each Hello of [`features.json`](../../companion/vectors/features.json), `phone/features` in each state and with several sessions, a feature for every question, a question refused without a word to the phone |
| Session | Hello and what comes before it, limits, unknown messages, the order of answers, the end from either side and at each packet |
| Features | Time, battery, locate, today, history, settings, ringing and forgetting, with the services' own answers and refusals; who sets the clock, asked before and after the wait, and a watch without a phone |
| Media | What plays in every state, texts at and over their limits, commands and the volumes that are passed over, who looks, a cover in pieces, replaced in the middle, resumed, wrong in every way and named again, a command that passes a cover, a session cut after every packet, hours in which nobody looks, and answers that come twice, too early or too late |
| Heart rate | Nothing of it on a watch without the sensor. With one its history in every size of page, the resting rates with the last page alone and over the ends of months, its setting, and a phone that knows only version 1 of the activity service. In `janus.companion.heart` what the service measures of the simulated sensor's pulse |
| Events | The shortest time between two and those that do not wait for it, one event for many changes, the latest value after waiting for credit |
| Lines | The second protocol, on its own endpoint beside ours |
| Hostile | Random bytes, messages, answers and flipped bits, a phone that is silent or takes nothing, the stack's lowest mark |

Time is virtual, so waits are short and intervals are compared as they are meant to
be. The random input is the same in every run. After a change to a schema, a vector or
the specification check that vectors and reference implementation agree:

```sh
python3 -I tools/companion/vectors.py --check
west twister -T tests/companion -p mps2/an521/cpu0/janus -A boards
```

## A phone for QEMU

The default QEMU build has no radio. A build with one has a Bluetooth controller on
the board's third serial line, UART2, in H4 packets, and the bridge's `--hci` joins
that line to a socket. [phone.py](../../tools/companion/phone.py) is the other end:
it holds the controllers, the air between them and a phone, on Google's Bumble, all
in one process. The firmware runs its real Bluetooth host, so pairing, bonds,
encryption and GATT are those of the watch. The controller is not.

Bumble is not one of the workspace's tools. Give it a Python of its own:

```sh
python3 -m venv ~/bumble && ~/bumble/bin/pip install bumble==0.0.236 protobuf
export JANUS_BUMBLE_PYTHON=~/bumble/bin/python
```

CMake reads the variable at a build's first configuration
(`-DJANUS_BUMBLE_PYTHON=...` later). The continuous integration has the versions of
[bumble.txt](../../.github/actions/setup/bumble.txt). Without Bumble the tests are skipped, and say so.

```sh
radio="$PWD/main/boards/mps2_radio.conf"
companion="$radio;$PWD/main/companion.conf"
overlay=-DEXTRA_DTC_OVERLAY_FILE=$PWD/main/boards/mps2_radio.overlay
page="$PWD/tests/support/link_test.conf"
kept="$overlay;$PWD/tests/support/log_ram.overlay"
jbm="$PWD/jbm/boards/mps2_chain.conf;$PWD/jbm/boards/mps2_radio.conf"
west build -b mps2/an521/cpu0/janus -d build/jbm-peer jbm -- \
    "-DEXTRA_CONF_FILE=$jbm;$PWD/tests/support/link_peer.conf" \
    "-DEXTRA_DTC_OVERLAY_FILE=$PWD/jbm/boards/mps2_chain.overlay;$PWD/tests/e2e/radio.overlay"
west build -b mps2/an521/cpu0/janus -d build/radio main -- \
    "-DEXTRA_CONF_FILE=$radio;$page" "$kept" -DJANUS_CHAIN_JBM_BUILD=$PWD/build/jbm-chain \
    -DJANUS_PEER_JBM_BUILD=$PWD/build/jbm-peer
west build -b mps2/an521/cpu0/janus -d build/link main -- \
    "-DEXTRA_CONF_FILE=$companion;$PWD/tests/support/companion_echo.conf;$page" "$kept"
west build -b mps2/an521/cpu0/janus -d build/phone main -- \
    "-DEXTRA_CONF_FILE=$companion" -DCONFIG_JANUS_LOGRAM=y "$kept"
ctest --test-dir build/radio -L companion --output-on-failure
ctest --test-dir build/phone -L companion -j2 --output-on-failure
ctest --test-dir build/link -L companion -j8 --output-on-failure
```

| Build | Tests |
| --- | --- |
| Radio alone | `qemu_link_page_alone`: the web page's link as it is without a companion, with its handles, its scan response and its 20 s. `qemu_link_page_asked`: the web page's [session](../architecture/link-session.md), nothing for a page that is not allowed, a page refused and let go, then allowed, and known again on its next connection and after a restart, but not after the watch was off. `qemu_link_page_peer`: the one client that [`CONFIG_JANUS_LINK_TEST_PEER`](../architecture/link-session.md) names is let in with nobody answering, and one at another address, or with the same bytes as a random one, is asked about and refused, before it and after it. `qemu_link_page_panel`: the same question on the watch's screen, with the number the page has, answered by a finger, given up and not answered, and the screen is free again each time. `qemu_link_page_untrusted`: a page that nobody lets in is let go after 90 s. `qemu_link_page_phy`: a central that refuses the 2M PHY, does not answer or has none is asked again so many times and no more. `qemu_link_page_flood`: one that writes without a pause, and asks to be let in meanwhile. `qemu_link_page_deaf`: one whose radio acknowledges nothing is let go after 3 s. The watch does not restart and serves the next page after both. `qemu_link_page_gone`: the connection goes in the middle of the answers, twenty times, the next page gets only its own, and the watch waits no longer for the one that is gone. `qemu_link_page_jbm`: [jbm_version_link.py](../../tests/scripts/jbm_version_link.py) has a JBM take a watch over and update itself, and JanusOS start after each on the same flash. The page is told the version that this JBM says of itself, then the new one's, none for a JBM without one, and an answer from before JanusOS has looked does not wait. It needs `-DJANUS_CHAIN_JBM_BUILD=<dir>`, a build of the [boot chain's JBM](#jbms-boot-chain). `qemu_link_peer_jbm`: [jbm_peer_link.py](../../tests/scripts/jbm_peer_link.py) has the same option in a JBM whose console answers nothing, on a watch of a model it does not know. A client at another address is refused by a finger, and JBM does not stay for it. The option's client is let in, the watchdog resets the watch, JBM waits without an end, and the client is let in again. It needs `-DJANUS_PEER_JBM_BUILD=<dir>`, a JBM with [link_peer.conf](../../tests/support/link_peer.conf) |
| Radio, companion and [echo](../../tests/support/companion_echo.c) | The other `qemu_link_*`: the companion's service and pairing, with an owner that sends back what it gets. `qemu_link_one_question`: a page and a phone's pairing ask in turns, and the page hears that JBM will be at another address once a phone is paired |
| Radio and companion, with `CONFIG_JANUS_COMPANION_HOST=n` | `qemu_link_no_owner`: nobody owns the service, and a session is refused |
| Radio and companion | JanusOS as a phone meets it. `qemu_link_whole`: a pairing, every service of the [protocol](../architecture/companion-protocol.md) but the music, and a restart. `qemu_link_whole_music`: what the phone plays, commands to it and one that passes a cover, the cover and the lines while somebody looks and not otherwise, the phone gone and back, and a phone without music. `qemu_link_whole_console`: what two threads print at once comes in whole lines. `qemu_link_whole_automatic`: who sets the clock, turned on either side and heard of on the other, a time refused while the user sets it, the choice kept over a restart, and on again without a phone. `qemu_link_whole_language`: the watch in the phone's language, in English by a tap on the watch, the phone's own language denied then and what comes with it too, the phone's again, a language chosen in the app kept over a restart, English as the phone is forgotten, and a language chosen without a phone kept over a restart. `qemu_link_whole_features`: what the released apps, one that lists nothing and a computer can do by the [examples of Hello](../../companion/vectors/features.json), and Settings' Phone page with each of them, saved as `companion_features_*.png`. `qemu_link_whole_forget`: forgetting, asked for on either side. `qemu_link_whole_update`: a paired phone gets the key of the serial service without a question, the key works before and after a restart, the bond is still there, and neither a stranger nor a phone that was forgotten gets in |

The first two builds have [link_test.conf](../../tests/support/link_test.conf) as well, with the
three options that let a page in without anybody at the watch: a key that is always good, the
question answered on the console, and an address that is let in by itself. The bridge's `type y`
types there. All three have the watch's log
RAM ([log_ram.overlay](../../tests/support/log_ram.overlay)), where a client's key waits for the next
program.

[`tests/link`](../../tests/link/) runs the same rules without a radio, in JanusOS and in JBM: the
question and its answer, the client let in by its address, also as it connects while another's question
is still open, the 90 s, the record over a restart, the choice between the [three addresses](../architecture/link-session.md#three-addresses), and
a notification that waits or is still on its way as the connection goes.
[`tests/dfu`](../../tests/dfu/) has the session itself.

These builds do not have JanusOS's other scripts, which go by the board's clock. Each
scenario of [companion_link.py](../../tests/scripts/companion_link.py) starts its
own QEMU on a new flash file. The console is in `companion_<scenario>.log` in the
build directory, and is printed when the scenario fails. Most take 2 to 7 s. Those
that wait for a limit of 20 or 30 s take up to 60 s, so run them together (`-j`).

A computer that is busy with other things makes the scenarios slower, the QEMU as well
as the phone, and must not make them fail. So how long the watch takes for something is
the difference between two lines of its console by the watch's own clock
(`Watch.when`), never the time that passed here. That clock falls behind the host's
when QEMU gets no processor, so sit out one of the watch's limits with `Watch.sleep`,
which goes by it. Honest work takes longer on a busy computer by either clock: to show
that the watch does not wait for something, count what it says at the end of such a
wait, as `qemu_link_page_gone` does. What has no time of its own is waited for with a
lot of patience (`PATIENCE`), which costs time only when it never comes.

### By hand

`phone.py` is a phone at the terminal as well. Start it first, as the firmware looks
for its controller only once:

```sh
~/bumble/bin/python tools/companion/phone.py packets 01020304
build/link/bridge/janus_bridge --hci 127.0.0.1:6402 build/link/zephyr/zephyr.elf
```

It scans, pairs and writes the packets. Compare the numbers and answer on both
sides, on the watch with a tap (the bridge's `x finger tap 205 296 80`). `phone.py air` gives the watch a controller and no phone.
`--hci` also takes the path of a Unix socket, and any other server of HCI over TCP.
The Android emulator has one, with a controller for each connection. A phone on such
a server is `phone.py info --controller tcp-client:HOST:PORT`. Do not try that on a
server that somebody else's emulators are using.

A directory for `--hci` is for a firmware with `janus,sim-hci` in place of the serial line
([the life of a watch](#the-life-of-a-watch)), whose packets go through files in it many
times as fast.

A test of the protocol builds on the module's classes: `Air`, `Watch`, `Phone`,
`Link` and `Session`. `Session` has `send()`, `request()` and events, and takes
its packets from the reference implementation.

### What to know

- `--hci` implies `--host-clock`, as a controller cannot stand still with the board.
  Scripts work, and `wait` and `until` then count the host's time. Wait for console
  lines instead of times.
- A firmware built with a radio needs `--hci`. Bluetooth does not come up without
  a controller, and Zephyr stops the system after 10 s.
- QEMU's UART passes one byte at a time, each an interrupt. About 60 packets of
  244 bytes go there *and* back each second, and that takes the whole CPU. A thread
  above the storage's priority that sends without a pause for 4 s starves the
  threads the watchdog looks after, and the board restarts. The watch's
  controller shares memory with the CPU and has no such limit.
- On a host with far more to do than it has cores, the board's uptime falls behind the
  host's: SysTick's periods that end while QEMU does not run are counted as one.
- Random numbers in QEMU come from Zephyr's test generator. They are not random,
  and nothing here says anything about the quality of keys.

QEMU cannot show what depends on the watch's controller or on time: ranges, the
slow connection and retained idle, private addresses resolved by the controller,
how long the elliptic curve takes, and what a phone's own software
remembers of the watch.

## The life of a watch

[flows.py](../../tests/e2e/flows.py) goes through what a watch meets with the web page:
JBM just installed, a backup, the takeover, JanusOS installed, its updates and JBM's, a
JanusOS that does not come up, a link or a battery that fails in the middle. Both ends
are the real programs. At one end JBM and JanusOS run in QEMU, one after the other, on
one flash file. At the other the library that installs and updates runs in node, out of a
checkout of Janus-WebOTA, with the packages [mkpkg.mjs](../../tools/webota/mkpkg.mjs)
makes of the very programs that run. The library's own tests go through far more cases,
against a watch made up from what we think JBM does. This is where that is checked.

| Part | What it is |
| --- | --- |
| [watch.py](../../tests/e2e/watch.py) | The watch: [boot_chain.py](../../jbm/tests/boot_chain.py)'s boot loader and trampoline, for JBM and JanusOS both. It goes on by itself, start after start |
| [browser.py](../../tests/e2e/browser.py) | Chrome's part: a [phone](#a-phone-for-qemu) that connects, subscribes and writes as a page's calls to Web Bluetooth have it, and tells the page what Chrome would |
| [page.mjs](../../tests/e2e/page.mjs) | The page in node: the library, or the page of `tools/webota/` it was made from, with the same buttons |
| [case.py](../../tests/e2e/case.py) | A watch and a page together, what a user does there, and what the flash file has to hold afterwards |

After each case the flash file is looked at: both partition tables, the boot record, the
slots and `/sys` byte for byte, and that what is not JanusOS's is as it was. A watch at the
start of a case has its own firmware's data wherever JanusOS will have something of its own,
as a real one does.

Each case is of one watch, with its tables, its own JBM and JanusOS, and that watch picked at
the page. It is an HK10 Pro Max. With `ultra3-` before the name of a case it is an HK10 ULTRA3,
whose JanusOS is built at the [size of its screen](#the-ultra3s-screen): `ultra3-update`,
`ultra3-cut:code:lost:hcpu.260+`. There are four builds for that watch, a JBM and a JanusOS and
the next of each, so the cases with a program that hangs or crashes are the Pro Max's alone.

It needs Bumble (above), the key directory `mkpkg.mjs` needs, and a checkout of
Janus-WebOTA, which is only read:

```sh
export JANUS_BUMBLE_PYTHON=~/bumble/bin/python SIFLI02_KEYS=... JANUS_WEBOTA=~/janus-webota
.github/ci.sh e2e quick           # builds, then one case of each kind
.github/ci.sh e2e long 2/8        # the second eighth of all cases
e2e=($JANUS_BUMBLE_PYTHON tests/e2e/flows.py --builds build/ci --out build/ci/e2e
    --webota $JANUS_WEBOTA)
"${e2e[@]}" --list quick long     # the names of the cases
"${e2e[@]}" -v cut:code:lost:hcpu.260+
```

A case with a cut in it is called by where the cut is, so a failure can be had again by
its name: `cut:FLOW:HOW:MESSAGE` at one of the messages the page sends, or at an answer of
the watch's that the page then never gets, and `write:FLOW:PLACE:N` with the power gone in
the Nth write or erase of a part of the flash. Some are at fixed places, the others at
random ones that go by `--seed`. Of the boot record, the backup table and the device info
the long set goes to every write, and `most:FLOW:PLACE` holds that there are no more.

`busy` and `hasty` have a client that writes without end, and answers of the watch's
controller that come behind it, as a phone in the middle of an update makes them
([why](../architecture/threading.md#commands-to-the-bluetooth-controller)).

After a cut the watch has to start, and what was cut has to succeed when it is asked for
again. That alone does not show a sound watch: after a cut in the takeover or in JBM's
update, JBM's update also has to go in, and the watch has to go back from the new JBM as
from one that hangs.

No cut is let through. `takeover-cuts` and `takeover-cuts-b`, and `ultra3-takeover-cuts-b`, end
the power in every write and erase of the takeover, but for most of the pages it copies out of slot
B. A watch that nothing
starts again fails any case, and so does a change to the block of the table at 0x0
([boot-manager.md](../architecture/boot-manager.md#taking-the-watch-over)).

`ultra3-jbm-foreign` is an ULTRA3 on which its own update has put the JBM of the Pro Max, which
[does not serve it](../architecture/boot-manager.md#the-watches-a-jbm-serves) and leaves its screen
dark. The case goes the way out:

1. The page is let in with the two keys, as nothing can be seen on the watch. It says
   `jbm-foreign` and lets no package be sent, of either watch.
2. A page without rules sends them all the same. JBM refuses each, and nothing is written.
3. The user has the page restore the watch's own firmware. The backup table is then what it was
   before that JBM came, and nothing else is written.
4. The watch's own update puts the right JBM there, and JanusOS is installed.

The library sends a JBM only over an older one, unless the package is a file the user picked.
`self` and `self-mend` go back to the older JBM and give it as such a file. `self` also holds that
it is refused if it is not one.

Three things are as they were designed, and the refusals are checked with them:

- JBM gives the other slot up for an install in the boot record when it is asked for one,
  before it has seen the package; the library looks through the package before it asks.
- A package says nothing to the watch of the model it is for, so only the page can refuse
  another model's. JBM refuses a package only if the page tells it that another model is picked.
- So a JBM for other watches goes in if its package says that it is for this one. It sees on its
  trial that it is not and restarts the watch, and the JBM before it gives it up
  (`refuse-foreign`). A JanusOS for another screen does not look: it starts and is kept.

### How it stands in for the watch

- The programs run from their ELF files. Which one is started is read out of the slot: its
  bytes have to be, whole, those of one of the programs the test was given. Anything else
  there is a watch that is dead, and the case fails.
- Each JBM serves the watches of its kind alone, as the watches' own do.
- JBM's builds have `CONFIG_JBM_TEST_WHOLE`. The takeover then copies the whole program,
  not a page of a made up one, and JBM knows its slot by comparing its own bytes, as on
  the watch.
- The radio is not a serial line here but `janus,sim-hci`
  ([hci_sim_semihost.c](../../drivers/bluetooth/hci_sim_semihost.c)), two files the board
  reads and writes, given by the bridge's `--hci DIRECTORY`. The serial line takes 8 KB/s,
  the files 400, and a JanusOS with its `/sys` is 8 MB. The board says when it has taken a
  packet, and the phone sends no more than a controller has buffers for.
- JBM's options for the radio are the watch's
  ([mps2_radio.conf](../../jbm/boards/mps2_radio.conf)): the buffers, the queues and the
  MTU, so that what is lost there is lost here.
- The page's library refuses a program that is not linked for the watch, JBM's own update
  too. No program for QEMU is, so this one check is shown a watch's first words. The package
  goes as it is.
- The updates to JanusOS have another `/sys` than the first: the same files, and
  something in blocks no file uses.

Whether a client may use the watch the programs ask on their console too
(`CONFIG_JANUS_LINK_TEST_ANSWER`). `Case.trusted()` allows the page if it shows the same
number. From then on the messages are sealed. The page tells the test the keys, so that a cut
can still be at a message by its name, and the messages of two pages can be compared.

The bridge's `--ram FILE` keeps the board's RAM over a reset, and a power cut takes the file
away. So the page's key goes into the next program through the log RAM, as on the watch, and
is lost with the power: the watch then asks again, and JBM may be at its second address.

The step from the watch's own firmware to JBM cannot run here, as that firmware does not.
The flash is made as that step leaves it, before a case or in the middle of one. Nor does this
show the radio's real speed, what Chrome and the phone's own Bluetooth remember of a watch, or
anything of the watch's controller.

## The simulator's page

`west build -d build/qemu -t serve` starts the firmware and serves its page on
`127.0.0.1:8081`: the watch, its crown and side key, and a panel that sets what a
watch meets, which is the battery and the charger, the steps, the time and a phone. In JBM it
has a web page that asks to connect. It is the page of JanusOS and of JBM. The firmware says which it is, and the page
then has only what that program has. It is in Chinese and English, follows the
browser at first and remembers what is chosen, as with light and dark.

What a hand does goes in where it does on a watch:

| Hand | Page | Line to the board | From there |
| --- | --- | --- | --- |
| Turns the crown | Wheel or drag on it, `↑` `↓`, the buttons | `c N`, detents | [keys.c](../../ports/mps2/keys.c) moves the two contacts on the emulated GPIO port, the crown's driver counts them |
| Presses the crown or the side key | `C`, `S`, and `P` for a hold. In JBM a button for both at once, which a pointer cannot hold | `k crown\|side down\|up` | keys.c moves the key's pin, `gpio-keys` debounces it |
| Touches the screen | Pointer | The ring in shared RAM | [screen.c](../../ports/mps2/screen.c) gives it to LVGL, and its start and end to Zephyr's input as a touch panel's driver does. In JBM it puts the finger on the emulated touch controller, whose driver tells the rest |

Zephyr's events then go through [port_default.c](../../ports/port_default.c) in JanusOS and
through [keys.c](../../jbm/start/keys.c) in JBM, the same code as on a watch. So a crown press
opens the launcher, one of the side key the control center, a side key held for 3 s the power
menu, and a page left alone for 10 s, or JBM for its own time, a dark screen. A key or a finger lights it and does nothing else. A turn
lights JBM but not JanusOS. Some answers differ from a watch's:

- A power off confirmed in the power menu closes it, prints
  `power off confirmed: a simulator stays on` and leaves the watch on.
- A script's run keeps the screen lit until `x idle on`.
- On a page the watch starts with no steps and no paired phone, as a new one. Steps start again at
  0 with the firmware. The phone's state is kept over a restart. A script's run starts with the
  numbers the tests' pictures have.
- A watch puts a chosen face on once it is lit. The page lights it for that (`x light`).

The panel shows what the firmware says of itself, not what was clicked last. Once a page is
served, the firmware sends each value on its line `V NAME FIELD=VALUE ...` as it changes
([main/sim/page.c](../../main/sim/page.c), [jbm/sim/page.c](../../jbm/sim/page.c)), and the
bridge gives them to every page that connects. While the firmware starts over or the
bridge is not reachable, the page says so, dims the last values and turns its controls off. If the
firmware says nothing for 20 s, it can still be started over. A firmware
that stops later, as after `x crash`, still shows as connected: its log tells.

**Restart firmware** first has the services write what they hold for `/user`. **Erase user data**
asks first, then erases `/user` and starts over. The page's folded parts have the resources
broken and mended, the log, and the [debug commands](../../ports/sim/sim_cmd.h).

The page is [plain files](../../ports/host/web/) that the bridge has inside
([embed.cmake](../../ports/host/embed.cmake)). It loads nothing from elsewhere. The bridge listens
on `127.0.0.1` alone unless `JANUS_QEMU_SERVE` names another address, and refuses a WebSocket from
another site's page. It asks nobody for a password, so name no address that others reach.

A control of the page carries its lines in the HTML: `data-send` has them, `data-from` names the value
it shows, `data-when` the state it needs and `data-in` the program that has it. A test uses them the
same way, so a button cannot stay when what it was for goes:

| CTest | What it does |
| --- | --- |
| `sim_page` | Reads the page alone. Every control has lines or a function, the watch faces and languages are those of `assets/`, every text is in both languages and is used, and nothing comes from outside. Also checks that the two tests below read a console line right that another thread tore |
| `qemu_sim_page`, `jbm_q_sim_page` | Start the bridge on a free port and use every control the program has with the page's own code. The firmware or the bridge must know each line, the value must become the one chosen, and a control that needs a state must end it. Whoever asks to connect is refused and allowed by a tap, and answered by the keys. JanusOS then restarts with what it kept, and erases it |
| `qemu_sim_keys`, `jbm_q_keys` | The crown and the side key by their lines: turned, pressed, held, both at once, and on the dark screen |

They need Node.js 20.11 or later and no browser
([sim_page.mjs](../../tests/scripts/sim_page.mjs)). How the page looks they do not see: after a
change open it in both languages, light and dark, on a phone's width, while it restarts and with the
bridge stopped.

## The page for the watch

`node --test tools/webota/test/*.test.mjs` runs the [page's](../architecture/firmware-update.md#the-page-and-the-gate)
modules, and the page whole with stand-ins for the browser, against a made-up watch. Its cases run at a
watch without the [gate](../architecture/link-session.md) and at one with it.

| Test | What it holds |
| --- | --- |
| `session.test.mjs` | The page's session and the made-up watch's, against the [vectors](../../dfu/vectors/README.md) |
| `gate.test.mjs` | One number an update, refusals, the key over a restart, a reload, a second address and a JanusOS from RAM, which is asked for each time. With `ALL=1` a link lost at every message instead of every fifth |
| `plain.test.mjs` | A watch without the gate gets what the page sent before there was one, byte for byte |

`plain.json` has the sums for the last one. [`plain.mjs`](../../tools/webota/test/plain.mjs) makes them again.
Do that only in a change that is meant to send older programs something else.

[`pagetest.mjs`](../../tools/webota/cdp/pagetest.mjs) goes through the page in a headless Chrome against the
same made-up watch, without Bluetooth, and leaves pictures of it:

```sh
node tools/webota/cdp/pagetest.mjs OUT [CASE...]
```

`MODEL` is the watch, its packages and what is picked: `hk10promax` by default, `hk10promaxplus`, `hk10ultra3`, or
`unsupported` for a watch whose model is not picked. Two runs at once need a `PORT` each.

[`walk.mjs`](../../tools/webota/cdp/walk.mjs) drives the page against a real watch, on a machine with Bluetooth
and with Chrome started by [`chrome.sh`](../../tools/webota/cdp/chrome.sh). Allow the page on the watch when it
prints `walk: number NNNNNN`, within half a minute.

| Variable | Meaning |
| --- | --- |
| `NUMBERS` | A file to whose end a logger of the watch's console writes each number the watch shows, six digits a line. Another number than the page's is cancelled and fails the walk |
| `PICK_ID` | The addresses the chooser may pick, separated by commas. A watch with a paired phone has two, JanusOS's and JBM's. The walk picks the other one when the page asks for it. That of a [RAM image](ram-image.md) cannot be known before it starts: leave the variable out, with no other watch in reach |

## Touch targets

The simulator's command `targets` lists every [target](../architecture/graphics.md#targets) that
shows: its name, its place and size, and the area on which a finger gets it. A target is `bad` when
that area is less than 72 px (6 mm) either way, or when something else on it takes the finger. One
that the edge of a list cuts off is named, but not judged by its size.

```
target: about [22,84 366x84] gets 410x113
targets: 4, 0 bad
```

The CTest `qemu_targets` runs `tests/scripts/targets.bridge`. It opens every system page and panel
by taps such as a finger makes: rolling by 14 px, in the gap beside a row, and in the corner of the
screen for the back chevron. It takes the list on each page and accepts no `bad` target. A finger
that goes on for 40 px must open nothing, nor may one on a page's title or nearer to it than to a
row. A new system page or panel gets its lines in that script, or `x targets` in one of its own as in
`music.bridge`.

`tests/gui/test_gesture.c` covers a press that wobbles, lands beside its target or is kept by what
is nearer, and `tests/gui/test_paint.c` what the loader makes a target.

## Wrist gestures and screen priority

Run `motion`, `power_policy` and `wm` on QEMU. Check a change of posture
within and across FIFO batches, input during a turn, timestamp wrap,
interrupted confirmation and recovery from a parked stream. The emulated
bus transaction count must stay constant while waiting for motion.
[test_raise.c](../../tests/motion/test_raise.c) turns a made-up arm of either
side, quick and slow, with and without tremor, and shakes it. It has the hands type, look up from
the keys and go back. It counts raises and checks that each announced turn ends once and in time.

On a watch compare `power motion` snapshots before and after an idle
interval and a counted walk. Record the displayed and actual step counts,
unintended wakes or blanks, return to the parked state and any timeouts
or errors. Check both buttons, a natural raise, a lower, a held touch and
a modal view. Use the time from delivery to the revealed frame as the
software latency. Physical brightness needs a separate measurement.

## Replayed movement

A change to the step counter, the wrist gestures or the collector can be tried
on [recorded movement](../architecture/motion-recording.md). A recording is a CSV
of `ms,x,y,z` in mg, 20 ms a line; a jump of two samples or more is a gap. The quickest run is the
watch's own files on the host:

```sh
node tools/webota/replay.mjs host walk.csv -o walk.rows
```

QEMU runs the whole image, screen included. `--check` runs the host after it, with
the screen as QEMU saw it, and fails on the first difference:

```sh
west build -b mps2/an521/cpu0/janus -d build/replay main -- \
    -DEXTRA_CONF_FILE=$PWD/main/replay.conf \
    -DEXTRA_DTC_OVERLAY_FILE=$PWD/main/replay.overlay
node tools/webota/replay.mjs qemu walk.csv --build build/replay --check --speed 50
```

On a watch, build for its board with the same two files and a
[RAM image](#the-ram-image), as a replay's steps are counted into
the day. Connect the web page to it in a Chrome with DevTools, as
[`walk.mjs`](../../tools/webota/cdp/walk.mjs) does and leaves it, then:

```sh
node tools/webota/replay.mjs watch walk.csv --check -o watch.rows
```

Ten minutes are about 1040 lines to load, one request each. With `--speed` above 1 the
screen stays as it is.
Leave the watch alone meanwhile: a touch changes the screen, and with it the
gestures, though `--check` takes that into account.

`tests/motion_replay/` covers the replay device and the command.
`tools/webota/test/replay.test.mjs` covers the tool and the host's build. The CTest
`qemu_replay`, in a build as above, compares QEMU and the host on made-up movement:
a watch on a table until it parks, a walk, looks at the watch and a gap.

## Recorded wear

The [recorder](../architecture/motion-recording.md#recording) writes a day on the
wrist into blocks 704 to 793 of the flash. Take its three builds in this order,
each only after the one before has given the lines below. All are
[RAM images](#the-ram-image) that may write those blocks:

```sh
image() {  # NAME OVERLAY [OPTION]
    west build -b hk10promax/sf32lb525uc6/plus -d build/$1 main -- \
        -DEXTRA_CONF_FILE=$PWD/main/record.conf \
        -DEXTRA_DTC_OVERLAY_FILE=$PWD/main/$2 -DJANUS_RAM_IMAGE=ON $3
}
image record-check record_check.overlay
image record-trial record_trial.overlay -DCONFIG_JANUS_RECORD_TRIAL=y
image record-day record.overlay -DCONFIG_JANUS_RECORD_DAY=y
```

Connect the web page to the watch in a Chrome with DevTools, as for a
[replay](#replayed-movement). `recorder` stands for
`node tools/webota/motion-record.mjs`.

1. **Check.** The driver refuses to change any block, and the recorder has no
   code to do it: `record_hw_write` and `record_hw_erase` are not among the
   image's symbols. `recorder watch check` must end with these lines, but for
   `used`, the blocks that the installed system has in use in `/user`:

   ```text
   chip: id=cd7171 blocks=1024 pages=64 page=2048 spare=64
   protection: 0 of 1024 blocks open
   table: 0 blocks swapped
   user: at=0x2ea0000 size=0x4d60000 mount=0 used=57 in_window=0
   window: 704-793 blank=90 recorded=0 torn=0 other=0 bad=0
   refused: none
   ```

   Go no further if it refuses, if `in_window` is not 0, or if blocks are
   `other` or `torn`: they are listed on lines of their own, and hold something
   that no recorder has written.
2. **Trial.** `recorder watch check` gives the same but for `protection: 1 of
   1024 blocks open`. `recorder watch trial 704` then writes the first block full,
   reads it back and erases it, and adds:

   ```text
   trial: block=704 fine (0)
   trial: erase_us=... write_us=... write_max_us=... read_us=...
   trial: the block is blank again
   ```

   `write_us` and `read_us` are the mean of a page. The clock's step is a tick of
   the kernel, 1 ms.
3. **Day.** `recorder watch check` says `protection: 90 of 1024 blocks open`.
   `recorder watch start` begins. The first line of its answer must have
   `state=recording`, `to=flash` and `ended=no`. With `to=memory` the flash was
   refused, for the reason in the last line.

Then wear it. `recorder watch` shows how it stands: `pages` grows, `lost` and
`errors` stay 0. After a restart load the day's image again: it goes on by
itself after five seconds. The installed system does not know of the recording,
and may put files into the window, so do not wear the watch with it before the
export.

```sh
recorder watch stop
recorder export day.rec
recorder show day.rec --samples day.csv --marks marks.csv
node tools/webota/replay.mjs host day.rec --check -o day.rows
recorder watch erase 704-793
```

An export can be given again after the link broke, and while the recording runs.
Erase only once `show` has read the file. `erase: N blocks erased, 90 blank` is
the state the window was found in.

`tests/motion_record/` has the packing, the window and the service on the fake
NAND, a variant for each build and one for each chip that must be refused.
Every one compares all blocks outside the window before and after, and the
`cut` variant cuts the power in 70 page writes and 40 erases.
`tools/webota/test/motion-record.test.mjs` checks the reader against the watch's
own packing, built for the host. The CTest `qemu_record` runs the whole firmware
over a power cut to an export and its replay:

```sh
west build -b mps2/an521/cpu0/janus -d build/record main -- \
    "-DEXTRA_CONF_FILE=$PWD/main/replay.conf;$PWD/main/record.conf" \
    "-DEXTRA_DTC_OVERLAY_FILE=$PWD/main/replay.overlay;$PWD/main/record.overlay" \
    -DJANUS_RAM_IMAGE=ON -DCONFIG_JANUS_RECORD_DAY=y
ctest --test-dir build/record -R '^qemu_record$'
```

QEMU has no accelerometer, so the replay device is the sensor there.

## Recorded light

The [recorder of the heart rate's light](../architecture/heart-rate.md#the-recording) is tested with the
simulated sensor. The CTest `qemu_pulse` loads a made-up recording into the whole firmware, has it replayed while the watch
records, on the charger and with the screen dark, and has to fetch the same readings and samples:

```sh
west build -b mps2/an521/cpu0/janus -d build/pulse main -- \
    "-DEXTRA_CONF_FILE=$PWD/main/replay.conf;$PWD/main/pulse_record.conf" \
    -DEXTRA_DTC_OVERLAY_FILE=$PWD/main/replay.overlay -DJANUS_RAM_IMAGE=ON
ctest --test-dir build/pulse -R '^qemu_pulse$'
```

`tools/webota/test/pulse-record.test.mjs` checks the reader against the watch's own packing, built for this machine,
with links that break, files that were changed and the lines of a replay.

On a watch look at `held` and `missing` first: a recording on a wrist has neither, but for some samples `held` in its
first second, until the accelerometer is awake. `skin` is 1 on the wrist and 0 on a table. Nothing glows below
the watch after `state=done`.

## Graphics accelerator

Test the device and the draw policy independently. Keep the board,
orientation, input data, cache state, memory placement, CPU point and
instrumentation identical when comparing revisions. Use temporary
development images. Disable interactive input during the diagnostic.
Allow enough visible time for both tests to finish.

Run `tests/graphics` on QEMU for geometry rejection and dispatch boundaries. Verify that the
watch build selects the intended controller through `janus,blitter` and
that a build with `CONFIG_BLIT_SF32LB_EPIC=n` uses software. A device run
must reject another thread's collection with `-EPERM`, preserve the
original completion and recover after a missing interrupt.
Expect `epic_matrix: power runtime 1 cycle 1` with the watch defaults.
The test checks RCC clock status, PM state, nested references, zero
coverage and busy accounting through collection and fault recovery.
Repeat with `CONFIG_PM_DEVICE_RUNTIME=n` and expect `runtime 0 cycle 1`.
Run `lvgl_boundaries` on a GUI build after changing renderer integration.
The GUI Twister tests also open two sizes of one staged font, inject a
missing file, release the page owner and exercise both cursor close orders.
`janus.gui.staging` enables `CONFIG_JANUS_PRELOAD_LEDGER` with the 640 KiB
budget. It checks that requests share one staged copy per file and revision,
that two pages have the same outlines in either order, each read once, that opening
one again reads none, and that cancellation, a lease outliving its request, two requests at
once, concurrent reads, too little memory, and a change of the language or the revision, also while
outlines are read, leave each outline there once and the ledger balanced and empty at the end.
Reading ahead must have all weights of the present language and nothing else, and let a page
that has its outlines pass.
That run also stages a `Repeat`'s source as a shared dependency. The source
must stay while a plan's lease holds the page, and go with a failed
request, whether the reader rejected it or the system does not have it. The
run cancels a request while it stages the source and again
after expansion. Both GUI runs test the expansion in `test_source.c`, with
each limit at and over its value, every rejected source and child with its
line, each failed allocation and a cancel at every item without leaks.
`test_repeat.c` builds the expanded rows and checks a string `When` as its
field changes. It also checks that text in `equals` on an integer field
fails the page.
`test_scroller.c` moves content as a mechanical crown and a finger do, past its
ends and back, as [crown input](../architecture/input.md#verification) lists. It
judges times on the board's clock, so run it on a host that is not overloaded.
`test_indicator.c` checks the
[scroll indicator](../architecture/ui-format.md#the-scroll-indicator) without a
word of it in the pages. It shows once its page is first drawn, and only with
content past its element. A finger's drag, `gui_crown_turn()` and a scroll by the
program show it again, whole until 0.9 s after the last move and gone after the
0.25 s fade. Its track is the same for a list of two and a half screens and one of
a hundred, and its thumb as long as what shows is to the content, 12 px at least;
at each pixel past either end it stays there and gets shorter, down to 6 px. Of a
row in a column only the one that moves shows it. While the crown moves the list
nothing outside the `Scroll` is invalidated, nothing at all while the indicator
stays whole, and only its track as it fades. Content that comes to fit, the screen
going off and the page's deletion leave no animation, and twenty pages
leave no LVGL memory. A `Container` that LVGL alone lets scroll has none, nor has
an element with `scrollbar="off"`, whose only value `test_source.c` checks.
`test_scroll.c` compares a list on a picture with one that LVGL draws, also past
both ends, by as much as all of it.
Both GUI runs include `test_fonts.c`: two pages share one face per file and
size and one view per key, a view draws byte for byte what LVGL's fallback
chain drew, bitmap and release reach the answering face and stay balanced
over 50 redraws, envelope metrics, idle eviction, revision collection and a
missing code point. A face that moves from a direct handle to staging draws
ASCII and mixed text byte for byte like a font read straight from the file,
with no unstaged read; a TinyTTF font created without the manager has its
unstaged reads counted. With the ledger it also checks that an idle face keeps
an entry lease and no request, that a new request shares that entry without
reading the prefix again, and that the worker closes the file at eviction.
It fills the 640 KiB budget with private staged copies: a page that fits
only without the idle faces loads after one retry, a page that cannot fit
fails once with "staging budget exceeded", a reclaim that frees nothing
gets exactly one retry, and a missing file is never retried. Of two pages
staged at once with room for one, the other holds nothing and loads once the first has gone.

The suites that put [resources on `/user`](../architecture/resources.md) set
`CONFIG_JANUS_TEST_OVERRIDES`, as only a build with the resource editor or a RAM
image reads them otherwise. `janus.gui.sys_only` and `janus.companion.sys_only`
do not set it, as a release: what would fail each reader there makes no
difference to drive `S:`, its directories, the resource worker, the font catalog
and the list of languages. The CTest `qemu_user_files`
([user_files.py](../../tests/scripts/user_files.py)) starts the firmware on trial
over a `/user` with the watch face, the system's pages and the language packs of
JanusOS a034f902, of formats before the present ones, and with its settings. It
confirms itself, shows what `/sys` has, starts once more, has the settings and
leaves every file as it was.

The CTests `qemu_first_start_en` and `qemu_first_start_zh`
([first_start.py](../../tests/scripts/first_start.py)) start the firmware as an
install leaves it, on trial and with no `/user` of its own. Once the log says that
`/user` is formatted they open each surface of the launcher and each page of Settings, with the
control center over each, and go back, then open the power menu. They fail on a page that does not open, on `cannot stage`, and on a font or
language pack that `gui staging` lists twice; for that command the QEMU board sets
`CONFIG_JANUS_PRELOAD_LEDGER`. They print the bytes staged with the largest page
and at most. A new page of Settings needs its row in the script, a new page of the control center
its button, and a new surface its place in the launcher. When storage
counts a resource revision, `test_trial.c` checks in `janus.services.user_later` and,
in a build that reads resources on `/user`, `janus.services.user_later_overrides`.

`qemu_page_reads` ([page_reads.py](../../tests/scripts/page_reads.py)) opens surfaces of the
launcher, pages of Settings and those of the control center twice, in English and then in Chinese,
and counts the pages of the simulated NAND and the outlines each opening reads. Before that, the
outlines must have been read ahead in that language, and all three weights be there. The first opening may read the few
characters of a page that are in no pack, and the second none, and at most 170 pages in all. It
prints them as a table.

`qemu_staging_full` has the whole staging budget in use, with a page over a page of Settings and the
control center over that, in Chinese: `gui staging hold` takes what these leave of it. It holds how
much of the heap is used then, and that a page or a surface that finds no room does not open, is
named in the log, and opens once the budget has room again. Then it takes the budget once more, over
Now Playing with a cover, and has another track come.

`qemu_heap_mark` turns the panel off after the start, and again after Settings and the control
center: the [log line of the heap](../architecture/memory.md#allocations-and-lifetime) comes each time, as each
time more of it was in use than before.

`tests/fonts` tests the font catalog and resolver: each language's text
and `tnum` lists, `Zsye` skipped in the default order and in
`lang.scripts`, the weight table, replacement between face, `/user` and
`/sys` families, icon families, per-language style settings, every parse
and resolve failure with its path and line, each limit, allocation failure at
every step without leaks, and the system catalog as the build puts it on
`/sys`, each `family.txt` under 1 KiB. Its reader group runs the reader the
resource worker uses (`gui/zephyr/font_catalog.c`, compiled in as it is) on
that `/sys` and on a `/user` of its own, mounted over the erased partition
for the group: replacement of a family and of `stack.txt` and `styles.txt`
each on their own, a face's families apart from `fonts/`, a chosen file
missing or malformed over a good one with its path and line, then the retry,
the size and count limits, cancellation at every point the reader asks, the
allocator failing at each of its allocations, every file and directory handle
free after each, and the whole read on a thread with the worker's 12 KiB
stack.

The GUI tests compare LVGL's free bytes and live blocks exactly after pages
are built and abandoned, on a second round identical to a first: TLSF keeps a
small remainder inside a reallocated block, so a block's size after one round
can depend on unrelated earlier allocations, such as the language packs.

The text path has two parts. `tests/text` tests the pure functions with
every character one unit wide: at least 40 table-driven break cases (each
closing mark at a line start, each opening mark at a line end, `——` and
`……` at the fit boundary, Extension A, small Kana, Hangul, Latin, mixed
text, a long URL, invalid UTF-8 read without overrun) and emoji segmentation
(ZWJ family, flag, skin tone, keycap, tag sequence, unrecognized sequences,
ignorable code points). The console fails on any byte outside ASCII, so
failure messages escape text with `test_ascii()`. `tests/gui` `test_wrap.c`
lays out Chinese paragraphs with Noto Sans SC at 24 px and compares their
lines, checks each line's width with `lv_text_get_width()`, checks that Latin
text reaches the label byte for byte, that emoji draw as U+25A1 pixel for
pixel and count as placeholders, not missing, and that a page literal, a
translation, a template and a `bind` value break and reflow alike. It
prints the LVGL heap a label's binding takes. The GB2312 subset of Noto
Sans SC lacks U+2014 and U+201C, so those are covered only by `tests/text`.

Run the `janus_epic_dependencies` CTest on enabled watch builds. It
checks the device library for LVGL and vendor calls and the final image
for EPIC and EZIP runtime symbols.

1. Build with `CONFIG_JANUS_EPIC_BENCHMARK=y`. The diagnostic owns the
   device. There is no LVGL draw unit in this configuration. Wait for
   `epic_bench: complete` before saving the log for that boot.
2. In a separate build enable `CONFIG_LV_USE_CANVAS=y` and
   `CONFIG_JANUS_EPIC_DRAW_TEST=y`. Keep the benchmark disabled. Wait for
   `draw_test: complete 126 errors 0`. Check the odd-sized solid fill and
   half turn use software in automatic mode. Exercise a dropped completion
   and a failure on the second band without repeating an earlier blend.
   `draw_test: bands` reports the copies of composed bands, lost ones among
   them, and must say `wrong 0`. `draw_test: dimmed` compares bands that EPIC
   darkens with what the CPU makes of them, in all 31 steps: `wrong 0`, one
   step of a channel apart at most. The two times at its end, of a darkened band and
   of a copy, should be about the same.
3. Check both logs and export three tables.

```sh
python3 -I tests/scripts/epic_report.py matrix.log draw.log results --runtime 1
```

The engine table compares software and device wall times in nanoseconds,
including submission, cache maintenance and completion. The four operations
are fill, copy, translucent fill and translucent copy at 20 sizes or pitches.
Each has 21 repetitions. CPU time is sampled separately. The pixel table
covers transforms, formats, mask and background composition, placement in
internal and external memory, and concurrent display traffic. It records
differences from an independent fixed-point reference even for operations
excluded by the draw policy. Inspect edge errors separately from interior
errors. No write outside the clip is acceptable.

The draw table reports median microseconds including task setup for six
sizes and 21 inputs. Modes zero, one and two select software, automatic
dispatch and a forced attempt. A forced operation can expose a hardware
limitation. Automatic dispatch must stay within two RGB565 component
steps of software. A lost completion must leave a usable device and must
never apply a partial blend twice. Verify end-to-end display timing with
the launcher replay. No duration in these tables measures electrical
energy or panel refresh rate.

For a four-point comparison, add a third capture on a board that
supports manual CPUFreq. Keep the display idle timeout at ten seconds,
disable the automatic Janus requests and leave the SoC provider enabled.
Enable `CONFIG_JANUS_EPIC_BENCHMARK` and `CONFIG_JANUS_EPIC_CLOCK_MATRIX`.
On the Max+ or the ULTRA3 use `CONFIG_SF32LB52X_DVFS=y` and `CONFIG_JANUS_CPU_FREQ=n`.
Leave the screen blank and BLE disconnected during the measurements.
Check the restore result before using the watch again. Pass the log
as `--points points.log` in the command above.

For each enabled point the benchmark runs 101 trials of each operation
at sides 1, 16, 48, 96 and 160. It checks the live cycle rate across the
run and restores the first point on exit. The points table uses Hz for
frequency and ns for wall and CPU times. P50, P95 and P99 use nearest
rank. The four-point report checks the Max+ rates, order, pixel tolerance
and guards. A rate mismatch or a failed restore invalidates the run.

### Comparing graphics backends

Use the same board, CPU policy, staged images and cache state for each
pair. Save the matrix, draw, clock and [launcher](#verify-low-power-timing)
captures from separate boots. The candidate must pass the runtime PM
check. Older captures may predate that check.

```sh
python3 -I tests/scripts/epic_compare.py \
    --baseline baseline/{matrix,draw,clocks,replay}.log \
    --candidate candidate/{matrix,draw,clocks,replay}.log > paired.csv
```

The Bash command pairs measurements by dimensions, operation, CPU
frequency, renderer or interaction as appropriate. Each ratio divides
the candidate value by the matching baseline value. A blank ratio means
the baseline is zero. Keep the software control from each capture. Check
frame intervals, first display latency, device CPU time and memory use
separately. The tool rejects missing workloads, failed candidate power
cycles and regressions in direct-case peak, large deltas or edge coverage.
Review timing outliers and changes in dispatch manually. Moving work to
the CPU can reduce a job count while improving the frame time.
