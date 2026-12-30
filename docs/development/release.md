# Releases

A release is a tag. Pushing `v0.0.1` starts the
[release workflow](../../.github/workflows/release.yml), which runs every check
of the [continuous integration](testing.md#in-continuous-integration), packages
the firmware that run built, verifies the packages and publishes them on
GitHub. JanusOS and JBM are released together under one number. The workflow
installs nothing on a watch.

## Which file for which watch

A release is for the HK10 Pro Max+, and `<model>` in the name of a file is
`hk10promaxplus`. Nothing is given out for the HK10 Pro Max, `hk10promax`,
though its [board](../hardware/hk10promax.md) builds. The page that sends a
package knows both watches and does not send one made for the other.

| File | What it is |
| --- | --- |
| `jbm-<model>-v0.0.1-install.zip` | JBM for a watch with its own firmware, which takes it as an update of itself. The first one to install |
| `jbm-<model>-v0.0.1-update.zip` | The same JBM for a watch that has JBM already |
| `janus-<model>-v0.0.1.zip` | JanusOS with its `/sys`, installed from JBM |
| `janus-<model>-v0.0.1-trace.zip` | JanusOS that keeps the [power diary](../architecture/power-usage.md) |
| `jbm-<model>-v0.0.1-debug-install.zip`, `-debug-update.zip` | JBM that logs all its modules have to say and reports how much stack each thread used |
| `janus-<model>-v0.0.1-ram.zip` | JanusOS built to run from RAM, which leaves the flash alone |
| `jbm-<model>-v0.0.1-ram.zip` | The same JBM as in `-install` and `-update`, for the JBM on the watch to load into RAM |
| `symbols-v0.0.1.tar.xz` | The ELF file, map and configuration of each program, to read a crash with |
| `NOTICE` | Whose work is in the programs, with the licenses that must go along |
| `release.json` | What the release says of itself, for the install page: its version, the day of its commit, its watches and what is new in it |
| `SHA256SUMS` | The sums of all of the above: `sha256sum --check --ignore-missing SHA256SUMS` |

The two `-ram` files are for developers: JBM [loads them into
RAM](../architecture/boot-manager.md#a-program-in-ram) and starts them there,
and they write nothing by themselves. Send one with the
[developers' page](../../tools/webota/index.html), "Run a program from RAM".

[variants.json](../../tools/release/variants.json) is the one table of the
models and firmware. The build script, the workflows and the names of the files
all follow it, so a watch that is not in it is not built by the continuous
integration either. To give out firmware for one, try it on that watch, then add
its line. A firmware's `conf` are the fragments of its configuration and its
`cmake` the options CMake is given (`-D`).

A user installs a release with the install page, a project of its own
(Janus-WebOTA). It lists each public release that has a `release.json`, with
what is new in it, and brings the plain packages of each watch named there. It
takes nothing else of a release.

The trace and debug variants differ from the plain firmware in their
configuration only. [usage.conf](../../main/usage.conf) makes the trace variant
and [debug.conf](../../jbm/debug.conf) the debug one. The JanusOS for RAM is a
build of its own, made with the CMake option `JANUS_RAM_IMAGE`, and no other
firmware of a release has it on. None of them has a shell, an option for tests or
the assumptions of a bench supply. The debug variant listens to the touch panel
like the plain one.

Every JBM, the plain one too, loads [a program into
RAM](../architecture/boot-manager.md#a-program-in-ram). Only a client the
watch's user has allowed can send one, and that client could install a program
as well. JBM writes nothing for it, and a restart ends it.

[perf.conf](../../main/perf.conf) is not part of the trace variant. It builds
the [performance monitor](../architecture/performance.md#performance-monitor),
which costs time on every path it measures, and those are the paths of the user
interface. A trace variant is worn for days and has to feel and last like the
plain one. The diary counts what the system does anyway and writes to the flash
once an hour. Build with `perf.conf` by hand to measure an animation.

## The version

[janus_version.cmake](../../cmake/janus_version.cmake) gives each build its
version. The number is `CONFIG_JANUS_VERSION` and `CONFIG_JBM_VERSION`, whose
defaults must be equal.

| Version | When |
| --- | --- |
| `0.0.1` | The commit has the tag `v0.0.1` and no tracked file differs from it |
| `0.0.1-1a2b3c4` | Any other commit |
| `0.0.1-1a2b3c4-dirty` | A tracked file differs from the commit |
| `0.0.1+trace`, `0.0.1+ram`, `0.0.1-1a2b3c4+debug` | A variant, from `CONFIG_JANUS_VARIANT` or `CONFIG_JBM_VARIANT` |

A [RAM image](ram-image.md) is the variant `ram`, and `ramtrace`, which no release has, with
`usage.conf`: one word, as the longest version still has to fit the 28 characters its readers
keep.

A copy of the tree without git reads its commit from `.janus-rev`, one line that
whoever made the copy wrote: `1a2b3c4`, `1a2b3c4-dirty` or, for a commit with a
release's tag, `1a2b3c4 v0.0.1`.

Every reader of a version holds the longest one, `0.0.1-1a2b3c4-dirty+trace`:
JBM's look into an image, JanusOS's look into JBM's slot, JBM's screen, About,
the web page and the companion.
[version.h](../../boot/include/boot/version.h) has the length. The boot record
has 32 bytes for a name and a version and the power diary 23 for a version. Both
cut the end off a longer one. A JBM built before the length was raised holds 23
characters and finds no version in the image of a dirty variant. Releases are
shorter.

## Before the first release

Set these once in the repository on GitHub. No secret is needed: the packages
are signed with the example keys SiFli publishes, which the workflows fetch and
[check](../../tools/release/keys.py), and publishing uses the run's own token.

- Set `page` in [variants.json](../../tools/release/variants.json) to the address
  of the install page. The text of each release sends its users there. Until it
  is set, only a rehearsal gets past the first job.
- Protect `main` and require the checks of the CI workflow.
- Restrict who may create, move and delete tags `v*`.
- Leave the workflows' default permission at read. The publishing job asks for
  the one it needs.

## Make a release

The number in the tree is that of the next release, so usually there is nothing
to change.

1. Check that `main` is what is to go out and that its last CI run passed.
2. Compare the number in [main/Kconfig](../../main/Kconfig) and
   [jbm/Kconfig](../../jbm/Kconfig) with the tag you are about to make. Change
   both in one commit if the release is to have another.
3. Say what is new. Write it under the release's number in
   [changes.json](../../tools/release/changes.json) before you tag: at least one
   short line in English, and the same lines in Chinese. The install page and the
   release's text show them to people who wear the watch, so say what they will
   notice. Keep the entries of the releases before.
4. Rehearse it. Start the Release workflow by hand on `main`. It does
   everything up to the verification and publishes nothing. The files have the
   commit in their version, because there is no tag yet, and what is new is that
   of the number.
   [act](testing.md#in-continuous-integration) rehearses it on your own machine
   with the tag, in a clone:

   ```sh
   git clone -b main . ../janus-rehearsal
   git -C ../janus-rehearsal tag v0.0.1
   .github/act.sh -C ../janus-rehearsal -w build/act release v0.0.1
   ```

5. Try the packages on a watch. No check of the workflow runs a program built
   for the watch ([below](#what-the-verification-shows)).
6. Tag the commit and push the tag to the remote that is the repository on
   GitHub. `git remote -v` lists the remotes of a clone with their addresses. It
   need not be `origin`, and only a tag on GitHub starts the workflow:

   ```sh
   git tag -a v0.0.1 -m "JanusOS 0.0.1"
   git push <github-remote> v0.0.1
   ```

7. Follow the run. The release is a draft until every file is uploaded and has
   the sum it was verified with. Then it becomes public. The install page finds it
   by itself on its next daily run. To have it there at once, start that project's
   workflow by hand.
8. Raise the number in both Kconfig files to the next release's and commit it.
   What is built after a release is then `0.0.2-<commit>` and does not look
   older than the release. The next release would stop without it, because its
   number has to be higher than the last tag's.

## What the workflow does

| Job | What it does | Script |
| --- | --- | --- |
| Prepare | Stops before anything is built if the tag cannot be a release | [prepare.py](../../tools/release/prepare.py) |
| CI | All of `ci.yml`. It builds the watches' firmware with [build.py](../../tools/release/build.py), and that very firmware goes out | [ci.sh](../../.github/ci.sh) |
| Package | Signs the packages, collects the symbols and licenses, writes `release.json`, the sums and the release's text | [package.py](../../tools/release/package.py) |
| Verify | Reads all of it back and installs it in QEMU | [verify.py](../../tools/release/verify.py), [install.py](../../tools/release/install.py) |
| Publish | Only for a tag: draft, upload, comparison, public | [publish.sh](../../tools/release/publish.sh) |

The scripts run on any machine with the [activated workspace](getting-started.md):

```sh
export SIFLI02_KEYS="$PWD/build/keys"
python3 -I tools/release/keys.py "$SIFLI02_KEYS"
python3 -I tools/release/prepare.py
python3 -I tools/release/build.py --ctest
python3 -I tools/release/package.py
python3 -I tools/release/verify.py --jbm build/jbm-qemu --janus build/qemu
```

The last line takes the two QEMU builds of
[Getting started](getting-started.md). Everything goes to `out/release/`. The
same firmware gives the same packages and archive again, byte for byte.

## What the verification shows

For each package `verify.py` checks that

- the web page's own code reads it as the right kind, version and model;
- the images in it are the ones the CI built and fit the partitions of the
  build's devicetree;
- the firmware's configuration has no shell, bench supply or option for tests,
  and for the plain variants no diary or measurement;
- every JBM can load a program into RAM, and the JanusOS in the `-ram` package,
  and no other firmware, is built to run there;
- its sum is in `SHA256SUMS`, and nothing else is in the directory.

`release.json` has to name the version of the packages, the day of the commit
they were built of, in UTC, the watches that have every package the install page
takes, and what `changes.json` has of the number.

It then installs each JanusOS package in QEMU. The web page's own sender is
recorded sending the package, and a JBM built for QEMU receives that recording.
JBM checks the signature and the hashes, writes the slot and the sparse `/sys`,
reads both back, writes the boot record and hands over. The simulated flash is
then compared with the files that were built.

This shows that JBM accepts the package that goes out and that its bytes arrive
in the right place. It does not show that the program runs: it is linked for
the watch, and QEMU has no such machine. To cover the other half, a package made
in the same way of the JanusOS built for QEMU is installed through JBM and
started from the flash JBM wrote, until it draws the watch face.

Four things are left for a watch: the program itself with its drivers, the
watch's own firmware taking `-install.zip`, a JBM on a watch updating itself
from `-update.zip`, and one loading a `-ram.zip`. The packages of the last three
are read back but neither installed nor loaded. JBM's own update and loading a
program into RAM are tested with JBM's QEMU builds by the
[boot chain](testing.md#jbms-boot-chain).

## When it stops

Nothing is public until the last step of the last job. A release that stopped
leaves at most a draft, which only the repository's members see.

| It says | What to do |
| --- | --- |
| `main/Kconfig has 0.0.1 and jbm/Kconfig 0.0.2` | Give both the number of the release |
| `the tag is v0.0.2 and the number in main/Kconfig and jbm/Kconfig 0.0.1` | The tag is wrong, or the number was not raised after the last release |
| `0.0.1 is not higher than the last release, v0.0.2` | Take the next number. A number is used once |
| `changes.json does not say what is new in 0.0.2` | Write the entry of that number |
| `what is new in 0.0.1 has 3 en and 2 zh lines`, `is not one or more lines in each of en and zh` | Give both languages the same lines, each without a line break |
| `variants.json does not have the address of the install page` | Set `page` there ([before the first release](#before-the-first-release)) |
| `the tree differs from its commit` | On your own machine: commit it or work in a clone. On GitHub a step of the job changed the tree |
| `the commit ... is not on origin/main` | Merge it first. Releases are made from `main` |
| `builds with ... warnings`, `does not build` | Fix it on `main`. The end of the log is in the job, all of it in the artifact `failed-firmware-<model>`. An image that is too big does not link: a region `overflowed`, or the linker `cannot move location counter backwards` |
| A test failed | The artifacts `failed-qemu-*` and `failed-twister-*` have the logs and screenshots |
| `the firmware does not know its commit` | It was built in a copy of the tree without git. Build it in a clone |
| `notices.json says nothing of ...` | The firmware compiles a new outside repository. Add it with its license ([notices.json](../../tools/release/notices.json)) |
| `not to be given out: ... CONFIG_...` | An option crept into a variant. Find the file that sets it |
| `release.json: its ... is ..., not ...` | The packages and what the release says of itself are not of one release. Run the workflow again |
| `is not the file SHA256SUMS has the sum of`, `not the file that was built` | A file changed after it was made. Run the workflow again and do not publish by hand |
| `JBM did not install ...` | The artifact `failed-verify` has JBM's log |
| `what is on GitHub is not what was verified` | Run the publishing job again. It deletes the draft and starts over |
| `is public already` | It went out. Make a new release for a change |
| A download failed, a job ran out of time | Run the failed jobs again from the run's page |

If the tree needs a fix, the tag has to move to the new commit. That is fine as
long as the release is not public: delete the tag on GitHub and in your clone
and make it again on the fixed `main`.

Never move the tag of a public release and never replace its files. Someone may
have them on a watch. Fix the fault, take the next number and say in the old
release's text what is wrong with it.
