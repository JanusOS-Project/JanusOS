# DFU protocol

Decode transfers and report them through the configured sink. Keep hardware
transport and destination policy in their respective layers.

- Validate lengths, offsets and sequencing before consuming data.
- Keep partial input bounded. Release transfer state on disconnect or cancellation.
- Keep package parsing independent of JBM menu decisions.
- Let every message pass the gate in `dispatch()` and send through `dfu_send()`. Only what
  anybody may know goes out through `dfu_send_plain()`. A new message needs its place in
  `answer_to()`, in the table of [the session](../docs/architecture/link-session.md) and in the
  test's.
- The session's bytes are a contract with web pages and apps. Change the document,
  `tools/link/` and the vectors with them, and the version if an old client would fail.
- Wipe a secret where it ends, and compare it in constant time. Never log one.

## Verification

Run `tests/dfu/`, `python3 -I tools/link/vectors.py --check` and browser package
tests. Check truncated packets, invalid ordering, sink errors and a fresh session after
cancellation.

Review [Firmware updates](../docs/architecture/firmware-update.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
