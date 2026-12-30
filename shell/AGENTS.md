# Diagnostic commands

Keep command parsing and output separate from the subsystem executing the
operation. Preserve the optional shell configuration.

- Validate argument ranges and output capacity before dispatch.
- Describe reset or storage effects explicitly. Keep read-only inspection free of side effects.
- Avoid holding shared locks while sending output over the link.

## Verification

Run `tests/shell/` with valid, truncated and invalid input. Build JBM with
and without the shell fragment and check command availability.

Review [Configuration](../docs/development/configuration.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
