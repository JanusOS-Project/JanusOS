# Companion on a phone

This layer lets a phone use the watch: `host/` has the sessions, `feature/` what
a phone may ask for, and each protocol a directory of its own. `proto/` and
`vectors/` belong to the protocol's specification and to the phone's app too.

- Keep protocol, features and host apart. A protocol includes
  `companion/protocol.h` and `companion/feature/*.h` only. A feature knows no
  message, a host no protocol. Only `start/` names both ends.
- Reach the watch through the data center. A feature that needs what no topic
  has gets a topic, never a call into a service.
- Take nothing from a phone as true. Check each length before the bytes behind
  it, each value in the feature. Text is data: clean it before it is shown.
- Run on the companion's thread only. The endpoint's callbacks copy and return.
  Wait for nothing but `companion_session_send()` and `companion_session_key()`.
- Allocate at the start, nothing while a session runs. Give every queue, list and
  text a limit, and say what happens at it.
- Ask a phone for something with `host_ask()` only, which refuses what the phone does not
  offer. A question has a feature (`host/host.c`), and each protocol says by its own means
  which features a phone has, the Janus protocol by the table in `janus/core.c`. Never go by a
  version of an app.
- Tell the watch what a phone can do in `phone/features` alone. A new feature is
  [one row in each place](../docs/architecture/phone-features.md#add-a-feature), once
  the watch has a use for it.
- Return credit for a packet when it is finished with, not when it arrives.
- Handle the end of the session in every operation: its answer goes nowhere, and
  what it holds is free again.
- Send nothing on a timer of the watch's own, and subscribe only to what the
  phone has asked to hear of. `feature/no_phone.c` alone listens without one: a watch
  that knows no phone turns `settings/time.automatic` and `settings/locale.automatic` on
  again and drops the phone's language, there and nowhere else.
- Take a language from a phone only while `settings/locale.automatic` is on, or with
  `automatic` beside it. Send the two in one command.
- Write a limit in the schema's comment and in its `.options` file alike.
- Change the [specification](../docs/architecture/companion-protocol.md), the
  schemas, the vectors and `tools/companion/jcp.py` together, by the rules in
  its section "Change the protocol". Never change a field's number or meaning.

## Verification

Run `tests/companion/`. It has every vector, sessions with a phone in memory
against the real services, and hostile input. Run
`python3 -I tools/companion/vectors.py --check` after a change to the
specification's files. A new protocol needs its own endpoint in the tests, and
`tests/companion/lines.c` must keep working beside it.

Review [Companion link](../docs/architecture/companion.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
