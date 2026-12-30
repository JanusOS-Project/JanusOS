# Coding and review

Follow the [root instructions](../../AGENTS.md) and the instructions for each
affected directory. Use the existing subsystem's vocabulary and public types.

- Follow [the C formatting rules](../../.clang-format) with the formatter
  installed by setup. Use tabs, an eight-column tab width and a 100-column
  limit. Keep unrelated formatting out of a functional change.
- Follow the adjacent SPDX and copyright block conventions. Use clear English
  comments. Explain hardware constraints and ownership where code alone
  cannot express them.
- Put public interfaces in the layer's include tree. Document public APIs
  with Doxygen, including arguments, ownership, context, units, return
  values and error handling. Keep private helpers local.
- Pair acquisition with release on success, failure and cancellation. State
  whether a callback may block or outlive its owner. Keep interrupt work
  bounded and defer work that can sleep.
- Preserve compiler-enforced layer boundaries. Update tests for the observable
  behavior and document compatibility for persistent formats and ABI changes.

## Before review

Run the [checks and tests](testing.md). Compare results with the base revision
when a failure appears unrelated. Preserve the failing case. Explain the
reason for each focused commit and include a DCO sign-off. See the
[contributor agreement](../../CLA.md).

For each code change review the relevant subsystem instructions, root
instructions, README, guides and diagrams. Include required documentation
updates in the same change. Check that examples match the names and options
actually built.
