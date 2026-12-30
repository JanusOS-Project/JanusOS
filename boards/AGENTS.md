# Board definitions

Describe physical wiring, memory and model qualifiers here. Keep application
choices in their overlays and port behavior in `ports/`.

- Prefer existing bindings, clock providers and pin control groups.
- Coordinate every reserved region with both programs and their linker scripts.
- Keep simulator memory and input definitions compatible with their bridges.

## Verification

Inspect generated device trees, maps and configurations for every affected
variant. Verify both applications and include layout checks for storage changes.

Review [Porting a board](../docs/guides/porting-a-board.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
