# Resource names and revisions

This layer defines shared resource path validation and revision tracking.
The GUI filesystem adapter resolves files.

- Use the same roots and segment rules for readers and writers.
- Ask `resource_overrides()` before reading a resource from `/user`: a build
  without it, as a release, goes by `/sys` alone and leaves what is there.
- Keep private settings and staging paths outside the public namespace.
- Publish a revision change only when the replacement is visible, and none when no
  resource has changed: all that is staged is then staged a second time.

## Verification

Check invalid segments, missing overrides, replacement during an open read
and invalidation of staged content. Run `tests/sys/` and GUI resource cases.

Review [Resource resolution](../docs/architecture/resources.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
