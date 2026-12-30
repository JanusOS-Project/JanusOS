# Janus page reader

Keep the [page format](../../../docs/architecture/ui-format.md) independent
of LVGL, the filesystem and the window manager. The resource worker is the
only runtime parser. It lends immutable results to the GUI through a lease.

- Extend the grammar, value checks, renderer and format guide together.
  Design a new element or attribute first, as the [repository
  instructions](../../../AGENTS.md) require.
- Make a declaration explicit. Reject an ambiguous page, such as several
  crown targets without exactly one declared default, instead of choosing
  one implicitly.
- Keep each document bounded, reject unknown input and use the caller's
  allocator for every allocation that lives beyond a callback.
- Expand each `Repeat` with `ui_expand()` on the worker, after `ui_parse()`
  and before the document is lent, with the source the worker staged. Count
  the copies against the element and byte budgets and check each copy as a
  written element. The GUI never sees a `Repeat`; a plan refuses one.
- `tools/repeat_tool.c` builds `repeat.c` for the host, so that packaging
  and the fonts check read a source and expand its items as the worker does.
  Keep `repeat.c` to the C library and `grammar.h`, keep `read_source()`
  saying where it stopped, and run `tests/scripts/test_mksys.py` after
  changing it.
- Declare custom names and attributes with stable storage. The reader must
  never call into a widget or application while parsing.

Exercise malformed pages, exhausted allocations, cancellation and retry
in `tests/gui/test_source.c`. Verify that the renderer releases leases on
both failure and normal teardown. See the [loader guide](../AGENTS.md).
