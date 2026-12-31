# Root strip

Root owns the horizontal strip, its focus and adjacent view presentation.
Use the supplied provider to request and advance views.

- Preserve the lifetime of the immutable strip and provider passed to `root_attach`.
- Keep a system entry distinct from an app entry. Handle an unavailable neighbor.
- Schedule neighboring app pages after the first frame. Keep the original
  view alive until a staged replacement is complete.
- Take every drag across, also with nothing to slide in: none of it is a page's. Answer
  `GESTURE_LATER` for a page still being built, and call `gesture_retry()` once it is in its cell.
- Give a drag up from the lower edge to the provider, and only with the place it is for in the middle:
  on every other page the lower edge is the page's.
- Say which pages a swipe can show with `gui_still_pages()` whenever a cell changes and as the
  strip is uncovered, the middle one first.
- Restore focus and gesture ownership after a modal layer leaves.
- Replace a page the provider calls stale only from `renew()`: background
  steps, the root on top, no finger down, the successor complete with its
  texts. Keep the old page's visibility and its place among its siblings.

## Verification

Test both ends of the strip, interrupted swipes, a pending neighbor and a
round trip through the launcher. Verify index, visible host and foreground.
Change the language with an app's page in the middle and beside it.

Review [Root and layers](../../docs/architecture/window-management.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
