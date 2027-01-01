# Page manager

PM owns page references, the nested page stack and the lifetime of view
objects. Keep app admission and launcher gestures outside this layer.

- Pair successful acquisitions with `pm_page_drop`. Allow an owner to abandon a pending request.
- Keep system pages independent of app descriptors. Resolve app pages within their declared set.
- Build a page step by step on the bench, a screen that is never shown, and move it to the stage
  once it is complete, so that LVGL lays it out once.
- Give a page's box another content with `pm_swap_*()` only: built on the bench beside the one that
  shows, taken in one turn. The box and what refers to it stay, and there are never two in it.
- Unwind child pages before destroying their parent. Observe `CONFIG_JANUS_PM_DEPTH`.
- Take the top page off by one path: the edge swipe, a control's `close="true"` and
  `pm_back()` share its slide. A `close` on a page above no other does nothing and logs once.
- Say which pages a finger can move with `gui_still_pages()` whenever the stack changes: the
  top page and the one below. Never by a page's name or kind.
- End every page opened over another through `drop_opened()`, which tells a system surface once
  through its optional `page_closed`. Never name a destination there.
- A press on a control that opens a page prepares the page and nothing else: nothing visible,
  nothing published, `pm_open_pending()` false. It becomes the opening only with the click. Any other
  end drops the page with `pm_page_drop()`, untold, as it was never opened.
- Give no page up in silence. Set `s_why` where one fails; the log has its name and the reason
  once for each time it is asked for, and nothing for a press.

## Verification

Test nested open and back, cancellation during preparation, repeated acquisition,
invalid paths and the depth limit. Test `close` and `pm_back()` on a nested page and on
a home page, the action published before the slide. Test `page_closed` once on each path that
ends a page, and none for a swipe that springs back. Test a press let go of before and after the
page is ready, one that becomes a scroll and one whose page is unwound under the finger. Look for retained listeners after teardown.
On the watch, run the `page_close` step table (`tests/support/steps/`).

Review [Page integration](../../docs/guides/adding-a-page.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
