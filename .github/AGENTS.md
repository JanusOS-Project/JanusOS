# Workflows

`workflows/ci.yml` checks a commit and `workflows/release.yml` gives out the program of a tag.
`workflows/e2e.yml` tries a commit with one of Janus-WebOTA, for whoever calls it.
They say which job runs where, in what order and for how long. What a job does
is in a script that runs without GitHub: `ci.sh` here and those of
[tools/release](../tools/release/AGENTS.md).

- Keep logic out of the YAML. A step sets the environment and calls a script, so that a
  failure can be repeated in a workspace of one's own.
- Use only the actions of GitHub itself, few of them, each pinned to a commit hash with its
  version in a comment. Update both together.
- Download nothing without a pinned version and a SHA-256 in the script that fetches it.
  Ubuntu's own packages come from its signed archive.
- Split a job that comes near its limit into parts, a matrix of numbers that the script takes as
  `PART/PARTS`. The script deals the tests out by their place in the whole list, not by names kept
  by hand, and refuses a part that is empty or does not exist.
- Give every job a `timeout-minutes` and the least `permissions`. Only `publish` may write. A pull
  request needs no secret: the keys packages are signed with are SiFli's published example ones.
- Pass what an event says (a tag, a branch) to a script through `env`, never into its text.
- Hand files from job to job through `actions/handover`, which knows act's way as well. Put what a
  failed job leaves there too, as `failed-<job>`.
- Take the models and variants from `tools/release/variants.json`, through the scripts. A new
  variant needs no change here. Take the program of a release from what `prepare.py` puts out, and
  test both programs whichever is released.
- Keep `e2e.yml` fit to be called from Janus-WebOTA. There `github` speaks of that repository, so
  name the one to check out, JanusOS at the root, and take actions from that checkout alone. Its
  inputs are an interface: change that repository's call with them. It may be asked for an older
  JanusOS, so it can use only scripts and options that one has too, and keeps what is newer in itself. Let no commit that is asked for
  fall back to another one.
- Give nothing out of a run that somebody started by hand, on a tag either.
- Keep from run to run only what `actions/setup` fetches (the toolchain, QEMU, Bumble, the west
  workspace and the example keys), each by the content of the files that pin it. The firmware is compiled
  anew every time.
- Let the draft stay the last job. No job makes a release public: its owner does, by the command that
  the job prints once the files on GitHub are compared.

## Verification

Run `ci.yml` and `release.yml` with `act.sh` ([how](../docs/development/testing.md#on-your-own-machine)),
the release in a clone with the tag in it. Look at what the last job lists. Artifacts, GitHub's
cache and the draft itself only run on GitHub: the tests of `publish.sh` use a stand-in for
`gh`. Say so in a change to them.

Review [Testing](../docs/development/testing.md#in-continuous-integration),
[Releases](../docs/development/release.md) and the [repository instructions](../AGENTS.md)
when changing this contract.
