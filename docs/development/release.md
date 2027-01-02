# Releases

A release is a tag. JBM and JanusOS are released apart, each under a number of its
own:

| Tag | What it releases |
| --- | --- |
| `jbm-v0.0.2` | JBM alone |
| `janusos-v0.0.2` | JanusOS alone |
| `v0.0.1` | Both in one. There is this one release of the kind and there will be no other. It counts as the first of each program |

Pushing a tag of the first two forms starts the
[release workflow](../../.github/workflows/release.yml), which runs every check
of the [continuous integration](testing.md#in-continuous-integration), for both
programs whichever is released. It packages that program of the firmware the run
built, verifies the packages and puts them on GitHub as a draft. No other tag
starts it. You make the draft public yourself. The workflow installs nothing on a
watch.

## Which file for which watch

A release has the files below once for each of its watches, with the watch in the
name of the file:

| `<model>` | Watch | Which releases have it |
| --- | --- | --- |
| `hk10promaxplus` | HK10 Pro Max+ | All |
| `hk10ultra3` | HK10 ULTRA3 | Those made with its line in [variants.json](../../tools/release/variants.json). `v0.0.1`, `jbm-v0.0.2` and `janusos-v0.0.2` were made before it |

The two have [different panels](../hardware/hk10promax.md#the-ultra3), so the JBM
and the JanusOS of each are programs of its own. A package says which watch it is
for. The page that sends one goes by the watch that answers, whatever its user
picked: it sends no package of another watch, and none that does not say.

Nothing is given out for the HK10 Pro Max, `hk10promax`, though its
[board](../hardware/hk10promax.md) builds.

A release of JBM, `jbm-v0.0.2`, has

| File | What it is |
| --- | --- |
| `jbm-<model>-v0.0.2-install.zip` | JBM for a watch with its own firmware, which takes it as an update of itself. The first one to install |
| `jbm-<model>-v0.0.2-update.zip` | The same JBM for a watch that has JBM already |
| `jbm-<model>-v0.0.2-debug-install.zip`, `-debug-update.zip` | JBM that logs all its modules have to say and reports how much stack each thread used |
| `jbm-<model>-v0.0.2-ram.zip` | The same JBM as in `-install` and `-update`, for the JBM on the watch to load into RAM |

and one of JanusOS, `janusos-v0.0.2`,

| File | What it is |
| --- | --- |
| `janus-<model>-v0.0.2.zip` | JanusOS with its `/sys`, installed from JBM |
| `janus-<model>-v0.0.2-trace.zip` | JanusOS that keeps the [power diary](../architecture/power-usage.md) |
| `janus-<model>-v0.0.2-ram.zip` | JanusOS built to run from RAM, which leaves the flash alone |

Either has these beside them:

| File | What it is |
| --- | --- |
| `symbols-jbm-v0.0.2.tar.xz`, `symbols-janusos-v0.0.2.tar.xz` | The ELF file, map and configuration of each build, to read a crash with |
| `NOTICE` | Whose work is in JBM and JanusOS, with the licenses that must go along. It is the same list in both: the tool knows which repository's sources a program compiles, but not whose headers and fonts it has |
| `about.json` | What the release [says of itself](#what-a-release-says-of-itself), for the install page |
| `SHA256SUMS` | The sums of all the others: `sha256sum --check --ignore-missing SHA256SUMS` |

The joint release `v0.0.1` has the packages of both, `symbols-v0.0.1.tar.xz`, and
`release.json` in place of `about.json`. No release after it has a `release.json`.

The two `-ram` files are for developers: JBM [loads them into
RAM](../architecture/boot-manager.md#a-program-in-ram) and starts them there,
and they write nothing by themselves. Send one with the
[developers' page](../../tools/webota/index.html), "Run a program from RAM".

[variants.json](../../tools/release/variants.json) is the one table of the
models and firmware. The build script, the workflows and the names of the files
all follow it, so a watch that is not in it is not built by the continuous
integration either. To give out firmware for one, try it on that watch, then add
its line, and release [a JBM for it](#which-jbm-janusos-needs) first. A release is
for every watch in the table or is none: with a build or a package of one missing
it [stops](#when-it-stops). A firmware's `conf` are the fragments of its
configuration and its `cmake` the options CMake is given (`-D`).

A user installs a release with the install page, a project of its own
(Janus-WebOTA). It lists each public release that has an `about.json`, and the
joint one, with what is new in it, and brings the plain packages of each watch
named there. It takes nothing else of a release.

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

### What a release says of itself

```json
{ "format": 2, "program": "janusos", "version": "0.0.2", "date": "2027-01-02",
  "watches": ["hk10promaxplus", "hk10ultra3"], "needs": { "jbm": "0.0.1" },
  "changes": { "en": ["..."], "zh": ["..."] } }
```

`date` is the day of the release's commit in UTC, `watches` are those of
[variants.json](../../tools/release/variants.json), each with every package the
install page takes, and `changes` what
[changes.json](../../tools/release/changes.json) says is new in that program.
`needs` is JanusOS's alone: the oldest JBM it may be installed through.

### Which JBM JanusOS needs

A watch may have any JBM that was released. When JanusOS starts to need
something that older ones do not do, raise `needs.jbm` in
[variants.json](../../tools/release/variants.json), the one place that has it. It
has to be the number of a JBM that was released, and this commit's own JBM may
not be older. `about.json` and the release's text get it from there.

It is one number for all watches, and a watch need not have a JBM of it: the
first release of JBM with files for a watch may be a later one. The install page
offers a watch the newest JBM that names it in `watches`, and no JanusOS as long
as there is none. So JanusOS is not released for a watch before a JBM is, from
`needs.jbm` on. `prepare.py` looks for one for each watch, in the table that the
commit of each release has.

## The version

[janus_version.cmake](../../cmake/janus_version.cmake) gives each build its
version. JanusOS's number is `CONFIG_JANUS_VERSION` in
[main/Kconfig](../../main/Kconfig), JBM's is `CONFIG_JBM_VERSION` in
[jbm/Kconfig](../../jbm/Kconfig). They have nothing to do with each other.

| Version | When |
| --- | --- |
| `0.0.2` | The commit has the program's own tag, `janusos-v0.0.2` or `jbm-v0.0.2`, and no tracked file differs from it |
| `0.0.2-1a2b3c4` | Any other commit, also one that only the other program was released from |
| `0.0.2-1a2b3c4-dirty` | A tracked file differs from the commit |
| `0.0.2+trace`, `0.0.2+ram`, `0.0.2-1a2b3c4+debug` | A variant, from `CONFIG_JANUS_VARIANT` or `CONFIG_JBM_VARIANT` |

A [RAM image](ram-image.md) is the variant `ram`, and `ramtrace`, which no release has, with
`usage.conf`: one word, as the longest version still has to fit the 28 characters its readers
keep.

A copy of the tree without git reads its commit from `.janus-rev`, one line that
whoever made the copy wrote: `1a2b3c4`, `1a2b3c4-dirty` or, for a commit with
releases' tags, `1a2b3c4 jbm-v0.0.2 janusos-v0.0.2`.

Every reader of a version holds the longest one, `0.0.2-1a2b3c4-dirty+trace`:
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
[check](../../tools/release/keys.py), and the draft is made with the run's own token.

- Set `page` in [variants.json](../../tools/release/variants.json) to the address
  of the install page. The text of each release sends its users there. Until it
  is set, only a rehearsal gets past the first job.
- Protect `main` and require the checks of the CI workflow. The firmware of each
  watch is a check of its own, `Firmware, <model>`: require that of a new watch
  too.
- Restrict who may create, move and delete tags: `jbm-v*`, `janusos-v*` and,
  for the joint release, `v*`.
- Leave the workflows' default permission at read. The job that makes the draft
  asks for the one it needs.

## Make a release

The number in the tree is that of the program's next release, so usually there is
nothing to change. When both programs go out, release JBM first and JanusOS once
JBM is public: a watch gets a new JBM before a new JanusOS. The two may be of one
commit.

1. Check that `main` is what is to go out and that its last CI run passed.
2. Compare the program's number, in [jbm/Kconfig](../../jbm/Kconfig) or
   [main/Kconfig](../../main/Kconfig), with the tag you are about to make. The
   other program's number does not matter.
3. Say what is new. Write it in
   [changes.json](../../tools/release/changes.json), under the program and the
   release's number, before you tag: at least one short line in English, and the
   same lines in Chinese. The install page and the release's text show them to
   people who wear the watch, so say what they will notice. Keep the entries of the
   releases before.
4. For JanusOS, ask whether it still works with the JBM that `needs.jbm`
   [names](#which-jbm-janusos-needs), and whether each watch has a JBM.
5. Rehearse it, as the long set of [the life of a watch](testing.md#the-life-of-a-watch)
   runs nowhere else. Start the Release workflow by hand on `main` and choose `jbm`,
   `janusos` or `both`. It does everything up to the verification and publishes
   nothing. The files have the commit in their version, because there is no tag
   yet. [act](testing.md#in-continuous-integration) rehearses it on your own
   machine, a tag's in a clone that has the tag:

   ```sh
   git clone -b main . ../janus-rehearsal
   git -C ../janus-rehearsal tag jbm-v0.0.2
   .github/act.sh -C ../janus-rehearsal -w build/act release jbm-v0.0.2
   ```

   Without a tag, `.github/act.sh release both` does what starting it by hand does.

   When the page has to change for this release, rehearse with its new commit before it is given
   out, as `webota`. Once it is out, rehearse without it:

   ```sh
   gh workflow run release.yml --repo JanusOS-Project/JanusOS --ref <branch> \
       -f program=both -f webota=<commit of Janus-WebOTA>
   ```
6. Try the packages on each of the watches. No check of the workflow runs a
   program built for one ([below](#what-the-verification-shows)).
7. Tag the commit and push the tag to the remote that is the repository on
   GitHub. `git remote -v` lists the remotes of a clone with their addresses. It
   need not be `origin`, and only a tag on GitHub starts the workflow:

   ```sh
   git tag -a jbm-v0.0.2 -m "Janus Boot Manager 0.0.2"
   git push <github-remote> jbm-v0.0.2
   ```

   and for JanusOS

   ```sh
   git tag -a janusos-v0.0.2 -m "JanusOS 0.0.2"
   git push <github-remote> janusos-v0.0.2
   ```

8. Follow the run. It ends with a draft, which only the repository's members see,
   when every file is uploaded and has the sum it was verified with. Its last job,
   Draft, prints the address of the draft and the command that publishes it.
9. Look at the draft and [publish it](#publish-the-draft) with that command. The
   install page finds the release by itself within a day. To have it there at once,
   start that project's workflow by hand.
10. Raise the number of that program in its Kconfig file to the next release's and
    commit it. What is built after a release is then `0.0.3-<commit>` and does not
    look older than the release. The program's next release would stop without it,
    because its number has to be higher than that of its last tag.

### Publish the draft

JBM's draft and JanusOS's are published by different commands:

```sh
gh release edit jbm-v0.0.2 --repo JanusOS-Project/JanusOS --draft=false --latest=false
gh release edit janusos-v0.0.2 --repo JanusOS-Project/JanusOS --draft=false --latest
```

GitHub calls one release of a repository the latest. The badge in the README and
`releases/latest` lead there, so it has to be JanusOS's. Say it each time:

- A draft cannot be the latest, and nothing in GitHub's documentation says that it
  keeps what it was made with for later. What counts is what is said when it is
  published.
- Said nothing, a release that is published becomes the latest: `make_latest` of
  GitHub's [REST API](https://docs.github.com/en/rest/releases/releases#update-a-release)
  is `true` by default then. `gh release edit` sends it only if it is given
  `--latest`. So JBM's needs `--latest=false`.
- Both go out in one request, `draft` false and `make_latest`. `gh release create`
  publishes a draft of its own with the same one, so the command needs no second step.
- Do not publish JBM's on the website. Left without **Set as the latest release**
  there, the label is given [by the version](https://docs.github.com/en/repositories/releasing-projects-on-github/managing-releases-in-a-repository)
  and can still go to JBM.

If the wrong one is called the latest, `gh release edit janusos-v0.0.2 --latest`
puts it right.

## What the workflow does

| Job | What it does | Script |
| --- | --- | --- |
| Prepare | Finds the program from the tag, and stops before anything is built if it cannot be a release. Finds [which install page is out](#the-install-page-that-is-out) | [prepare.py](../../tools/release/prepare.py), [deployed.py](../../tools/release/deployed.py) |
| CI | All of `ci.yml`. It builds the watches' firmware with [build.py](../../tools/release/build.py), each watch's in a job of its own, and that very firmware goes out | [ci.sh](../../.github/ci.sh) |
| The life of a watch, long | Beside the CI, all cases of [the life of a watch](testing.md#the-life-of-a-watch) that the CI's `quick` leaves out, in 8 parts, with the [install page that is out](#the-install-page-that-is-out). A failure makes the run fail but does not keep the draft from being made | [e2e.yml](../../.github/workflows/e2e.yml) |
| Released | Beside the CI, builds for QEMU the [released programs](#with-what-watches-have) that the new one is tried with | [partner.py](../../tools/release/partner.py) |
| Package | Signs the program's packages, collects its symbols and the licenses, writes `about.json`, the sums and the release's text | [package.py](../../tools/release/package.py) |
| Verify | Reads all of it back and installs it in QEMU, also with the released programs | [verify.py](../../tools/release/verify.py), [install.py](../../tools/release/install.py) |
| Draft | Only for a tag that was pushed: draft, upload, comparison. It publishes nothing | [publish.sh](../../tools/release/publish.sh) |

The scripts run on any machine with the [activated workspace](getting-started.md):

```sh
export SIFLI02_KEYS="$PWD/build/keys"
python3 -I tools/release/keys.py "$SIFLI02_KEYS"
python3 -I tools/release/prepare.py --program jbm
python3 -I tools/release/build.py --ctest
python3 -I tools/release/package.py --program jbm
python3 -I tools/release/partner.py janusos@v0.0.1 jbm@v0.0.1
python3 -I tools/release/deployed.py
git clone https://github.com/JanusOS-Project/Janus-WebOTA build/webota
git -C build/webota checkout <the commit deployed.py names>
python3 -I tools/release/verify.py --program jbm --webota build/webota \
    --jbm build/jbm-qemu --janus build/qemu janusos@v0.0.1 jbm@v0.0.1
```

and the same with `janusos`. `prepare.py` says which released programs the last two
take. `verify.py` also takes the two QEMU builds of
[Getting started](getting-started.md), and then needs the page as well; without them it only
reads the files back, and without `--webota` by the browser tools alone.
`build.py` leaves the firmware of both programs in `out/release/firmware/`, and each
release goes to a directory of its own, `out/release/jbm/` or `out/release/janusos/`.
The same firmware gives the same packages and archive again, byte for byte.

## What the verification shows

For each package `verify.py` checks that

- the code of the browser tools, `tools/webota/`, reads it as the right kind, version and
  model, and so does the library of the [install page that is out](#the-install-page-that-is-out);
- the firmware in it was built for that model, by its board and by what a JanusOS
  says it is for, and knows that watch: a JBM that does not would install nothing
  on it;
- the images in it, as either of the two reads them, are the ones the CI built and fit
  the partitions of the build's devicetree;
- the firmware's configuration has no shell, bench supply or option for tests,
  and for the plain variants no diary or measurement;
- every JBM can load a program into RAM, and the JanusOS in the `-ram` package,
  and no other firmware, is built to run there;
- its sum is in `SHA256SUMS`, and nothing else is in the directory.

No package of any watch may be missing. `about.json` has to name the program and
the version of the packages, the day of the commit they were built of, in UTC,
every watch of the table, the JBM that a JanusOS needs, and what `changes.json`
has of the number.

It then installs each JanusOS package of the release in QEMU, those of all watches
at once. The web page's own sender is
recorded sending the package, and a JBM built for QEMU receives that recording.
JBM checks the signature and the hashes, writes the slot and the sparse `/sys`,
reads both back, writes the boot record and hands over. The simulated flash is
then compared with the files that were built.

This shows that JBM accepts the package that goes out and that its bytes arrive
in the right place. It does not show that the program runs: it is linked for
the watch, and QEMU has no such machine. To cover the other half, a package made
in the same way of the JanusOS built for QEMU is installed through JBM and
started from the flash JBM wrote. It is on trial, as JBM's record says, confirms
itself there and formats `/user`. JBM then has to start it again, and it runs until
it draws the watch face.

Four things are left for a watch: the program itself with its drivers, the
watch's own firmware taking `-install.zip`, a JBM on a watch updating itself
from `-update.zip`, and one loading a `-ram.zip`. The packages of the last three
are read back but neither installed nor loaded. JBM's own update and loading a
program into RAM are tested with JBM's QEMU builds by the
[boot chain](testing.md#jbms-boot-chain).

### The install page that is out

People install a release with the page of
[Janus-WebOTA](https://github.com/JanusOS-Project/Janus-WebOTA), whose library is maintained
apart from `tools/webota/`. The newest commit there need not be out: its tests may have
failed, or still run. [deployed.py](../../tools/release/deployed.py) asks GitHub for the last
run of that repository's `pages.yml` that went well for `main`, after a push or started by
hand, and prints the commit it was of. The whole run uses this one commit, the CI's job with
the web page too. If GitHub does not
say, the release stops in its first job. It takes no other commit instead. Only a rehearsal can be
given another one, `webota`, and its first job says so. A tag's run ignores it.

A page given out while the release runs is not looked at, nor is one given out by running an
old run of `pages.yml` again, which its date does not show.

### With what watches have

The CI builds both programs of one commit. A watch has the other program from another
release. So a release is tried with released programs too:

| Release of | Is tried with | How |
| --- | --- | --- |
| JanusOS | The last released JBM, and the one `needs.jbm` names if that is another | Each package of the release is installed by that JBM. So is a package of this commit's JanusOS for QEMU, which confirms itself, and that JBM starts it again |
| JBM | The last released JanusOS | The new JBM installs it, it confirms itself, and the new JBM starts it again |
| JBM | The same JanusOS, installed by the last released JBM | It confirms itself. The new JBM then takes the place of the old one on the same flash and has to start it again |

`prepare.py` finds them by their tags and calls them `jbm@v0.0.1` or
`janusos@janusos-v0.0.2`. A tag counts as soon as it is there, so delete that of a
release that will not come out. The packages on GitHub are linked for the watch, so
`partner.py` checks out the tree of the tag and builds the program for QEMU. The
tree uses this workspace's `third_party/` if it pins the same sources. If not, its own
`tools/setup.sh` fetches them, which takes longer. The compiler and QEMU are always
those of the new release. An old JBM installs by the script of its own tree,
because its console commands may differ.

It adds little to a run. With 4 processors a build takes two or three minutes, and
it goes on beside the CI, which takes far longer. Verify takes about half a minute
more for each of them.

The two programs of one commit are tried together in any case. Where both are
released from it, that JanusOS does not count as the last released one for JBM:
no watch has it yet.

What stays open is JBM updating itself from the released one. These builds take no
update of JBM, so the new one is put in the old one's place. A watch that skips
releases is not covered either, apart from the JBM of `needs.jbm`.

## When it stops

Nothing is public until you publish the draft. A run that stopped leaves at most a
draft, which only the repository's members see. Do not publish the draft of a run
that did not go to its end.

| It says | What to do |
| --- | --- |
| `the tag v0.0.2 is not of the form jbm-v0.0.2 or janusos-v0.0.2` | Tag the program that is meant. A tag for both starts nothing on GitHub |
| `the tag is jbm-v0.0.3 and the number in jbm/Kconfig 0.0.2` | The tag is wrong, or the number was not raised after the program's last release |
| `0.0.2 is not higher than the last release of jbm, jbm-v0.0.2` | Take the next number. A number is used once by each program |
| `changes.json does not say what is new in jbm 0.0.2` | Write the entry of that number under the program |
| `what is new in jbm 0.0.2 has 3 en and 2 zh lines`, `is not one or more lines in each of en and zh` | Give both languages the same lines, each without a line break |
| `JanusOS needs JBM 0.0.3, which has no release` | Release that JBM first, or correct `needs.jbm` in [variants.json](../../tools/release/variants.json) |
| `JanusOS needs JBM 0.0.3, and the one of this tree is 0.0.2` | `needs.jbm` is wrong, or JBM's number was not raised |
| `there is no JBM for the HK10 ULTRA3: none released from 0.0.1 on is for it` | Release a [JBM with that watch](#which-jbm-janusos-needs) in `variants.json` first. A rehearsal only says it |
| `variants.json does not have the address of the install page` | Set `page` there ([before the first release](#before-the-first-release)) |
| `the tree differs from its commit` | On your own machine: commit it or work in a clone. On GitHub a step of the job changed the tree |
| `the commit ... is not on origin/main` | Merge it first. Releases are made from `main` |
| `builds with ... warnings`, `does not build` | Fix it on `main`. The end of the log is in the job, all of it in the artifact `failed-firmware-<model>`. An image that is too big does not link: a region `overflowed`, or the linker `cannot move location counter backwards` |
| A test failed | The artifacts `failed-qemu-*` and `failed-twister-*` have the logs and screenshots |
| `e2e: ... FAILED` | The artifact `failed-e2e-<cases>-<part>` has the consoles of the case. [Run it by its name](testing.md#the-life-of-a-watch), with the page's commit that the job `The commits` wrote to its log |
| `the firmware does not know its commit` | It was built in a copy of the tree without git. Build it in a clone |
| `no build of ... for ...`, `janus-<model>-v0.0.2.zip is missing` | A watch of the table has no firmware or no package. Its job `Firmware, <model>` did not go to its end, or `build.py` was given one model on your own machine |
| `built as the model ..., not ...`, `its model reads as ..., not ...`, `this JanusOS is built for the model ...` | The firmware or the package is another watch's. Nobody may get it: build again, and look for how it came there |
| `... for hk10ultra3: the program does not know this watch` | The JBM of this tree was built for the watch's board and cannot tell the watch. It has to learn it before it is released for it |
| `variants.json has no package of the kind ... for ...` | The install page takes that kind. Put the firmware's line back |
| `notices.json says nothing of ...` | The firmware compiles a new outside repository. Add it with its license ([notices.json](../../tools/release/notices.json)) |
| `not to be given out: ... CONFIG_...` | An option crept into a variant. Find the file that sets it |
| `about.json: its ... is ..., not ...` | The packages and what the release says of itself are not of one release. Run the workflow again |
| `is not the file SHA256SUMS has the sum of`, `not the file that was built` | A file changed after it was made. Run the workflow again and do not publish by hand |
| `JBM did not install ...` | The artifact `failed-verify-<program>` has JBM's log, in a directory named after what it was tried with |
| `JanusOS does not come up on what JBM installed`, `JBM does not start the JanusOS that is there`, below the name of a released program | The new program and the one watches have do not work together. If JanusOS needs a newer JBM, release that and raise [`needs.jbm`](#which-jbm-janusos-needs). Otherwise it is a fault |
| `a release of jbm is to be tried with a released janusos` | On your own machine: give `verify.py` the names that `prepare.py` says |
| `there is no ... to try it with` | Run `partner.py` with that name first |
| `there is no release to try jbm with` | The clone has no tags: `git fetch --tags` |
| `there is no workspace here` | `partner.py` needs the [workspace](getting-started.md) of the tree it is in |
| `jbm@v0.0.1 does not build for QEMU`, `the workspace of v0.0.1 is not to be had` | The old tree does not build with today's tools, or a source it pins is gone. The log is in the artifact `failed-partner-<name>` |
| `which page is out is not known: ...` | GitHub did not answer, or `pages.yml` of Janus-WebOTA has no run for `main` that went well. Look at that repository's runs, then run the job again. Do not put in a commit by hand |
| `the page that is out does not read a package`, `...zip: to the page that is out, ...` | The page people have cannot install this release. Give out a page that can first, then start over |
| `these are not in lib/watch-words.js`, in the job `The commits` | JBM says something that the page has no text for. Add it in Janus-WebOTA and give that page out, then start over |
| `JBM's sentences were not looked at: ...`, `no tag of a release of JBM came from ...` | The tags did not come, or `words` of Janus-WebOTA does not read that source. It is no pass: find out why |
| `has not the files of ...` | The directory is of another release |
| `what is on GitHub is not what was verified` | Run the job Draft again. It deletes the draft and starts over, and what you changed in the draft's text is lost |
| `whether there is a release ... is not known` | GitHub did not answer. Run the job again |
| `is public already` | It went out. Make a new release for a change |
| A download failed, a job ran out of time | Run the failed jobs again from the run's page |

If the tree needs a fix, the tag has to move to the new commit. That is fine as
long as the release is not public: delete the tag on GitHub and in your clone
and make it again on the fixed `main`.

Never move the tag of a public release and never replace its files. Someone may
have them on a watch. Fix the fault, take the next number and say in the old
release's text what is wrong with it.
