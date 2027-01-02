# Releases

These scripts decide whether a program of a tree can be released, build the firmware given
out, package it and check the packages. They contact no watch. Each has its use at its top.

- Release JBM and JanusOS apart: tags, numbers, files and what is new are one program's. Never make a
  release of one depend on the number of the other. `release.PROGRAMS` is what tells them apart.
- Count the joint `v0.0.1` as a release of both wherever the last release is asked for, and make no
  tag of that form again.
- Keep the models, the firmware, the files and CMake options that make a variant, the install
  page's address and the JBM that JanusOS needs in `variants.json` alone, and what is new in each
  release in `changes.json`, by program and number. `release.py` has the names of the tags and the
  packages and is what the others share.
- Release for every model of `variants.json` or not at all. Each has programs of its own, as their panels
  differ: where one lacks a build or a package, stop and name it, and let nothing of one model stand for
  another's.
- Keep `about.json` as the install page reads it (Janus-WebOTA, `tools/release.mjs`). A change of
  its form is a new `format`, which the page has to know first; a key more is none.
- Use Python's own library only and stop with `release.Stop`, which says every reason found and
  what to do about it. The [guide](../../docs/development/release.md#when-it-stops) lists them.
- Make packages with the browser tools' code (`mkpkg.mjs`) and read them with it and with the library
  of the page people install from, a checkout of Janus-WebOTA (`read.mjs --lib`). The two are
  maintained apart, so each is asked. Write no reader of your own: it would prove nothing about them.
- Take that page at the commit that is out (`deployed.py`), one for the whole run. Where it cannot be
  known, stop. Never take that repository's `main` in its place. Another commit is for a rehearsal
  started by hand, which puts nothing up. A release never takes one.
- Let `verify.py` compare with the build (`build.json`), not with what `package.py` meant to do.
  When an option must not go out, add it to `NEVER` or `PLAIN` there with the reason.
- Keep the outputs a function of their inputs: sorted names, the commit's time, which `build.py`
  notes in `build.json`, no host paths.
- Try a release with the other program as it was released, not only with that of its own commit:
  `prepare.py` names the tags, `partner.py` builds them for QEMU and `verify.py` stops without them.
- `install.py` reads the log lines of released programs, and `partner.py` runs the scripts of their
  trees. A line changed in JBM or JanusOS stays readable there in its old form as long as a release
  with it may be tried.
- Let warnings through in `build.py` only by their text, each with why it is there on purpose.
- Add a new outside repository or a file taken from others to `notices.json` with its license
  text. `package.py` stops at a repository that the firmware compiles and the list lacks. `NOTICE`
  has the whole list for either program: what a build compiles does not say whose headers it has.
- Never print the keys or keep them in the tree. `keys.py` fetches the published ones.

## Verification

Run `python3 -I tools/release/test_release.py`. It needs the workspace, for the licenses, and
Node, and makes its own trees, packages and keys. Then build one model and run `package.py` and `verify.py` on real
firmware, or the release workflow with [act](../../.github/AGENTS.md). For a new check, spoil what it
guards and see it stop.

Review [Releases](../../docs/development/release.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
