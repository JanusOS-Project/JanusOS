# Built-in applications

Keep descriptors and topic definitions in privileged code. Only files under
an application's `app/` directory execute as its application library.

- Register stable names in `builtin.c` and libraries in `CMakeLists.txt`. The catalog may be
  empty: whatever reads it copes with that.
- What is here is given out. An application for tests or as an example belongs in `tests/apps/`,
  which only a firmware for tests has (`JANUS_TEST_APPS`).
- Declare home, root eligibility and event ownership explicitly. Keep the launcher in WM.
- Say with `.needs` what an application cannot do without of the connected phone. It never looks
  at the phone's topics for that, and has no page of its own that says so.
- Never reference `wm/`. System surfaces share the descriptor and are defined in WM;
  `main/` appends them to `apps_builtin`.
- Use SDK calls in app code. Reset static state before restarting an instance.
- Declare pages in [Janus XML](../docs/architecture/ui-format.md) and
  keep actions in sync with the SDK handler table.
- Keep XML paths under the correct application identity even when sharing source.

## Verification

Exercise catalog validation, event routing, navigation and restart in
`tests/app/` and `tests/wm/`. Verify each shared implementation has independent state.

Review [Writing an application](../docs/guides/writing-an-application.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
