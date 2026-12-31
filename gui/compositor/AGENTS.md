# Compositor

A scene owns plane references. Captures are immutable GUI-thread surfaces, but for
`gui_capture_refresh()`, by the only owner of one and between two frames.
Live drawing callbacks borrow data that must remain valid during rendering.

- Zero-initialize scenes. Keep the source stable through every capture band or cancellation.
- Release the caller reference independently of the scene. Handle eviction of offered surfaces.
- Apply the active layer clip inside the compositor. Use gui_paint_clip()
  in live painters, and gui_paint_narrow() to cut off what an object draws of itself.
  Keep private draw task fields inside renderer code.
- Invalidate old and new bounds. Preserve circular clipping, opacity and backdrop coverage.
- List in a `gui_tiles_fn` exactly what the painter would paint. Leave a scene that has
  anything but opaque, unturned RGB565 pictures to the draw by planes, never draw part of it.
- Compose into a band only while it is not being copied, and keep it until its copy has
  succeeded. Never have the CPU write the layer while a copy is under way.
- Have a device darken (`gui_bands.dim`) only a band with one picture alone over a black ground, and
  have the CPU darken it again from the band if that copy fails.
- Thaw a plane only where its picture is what the painter would draw. Otherwise make it live.
- Keep the picture of a scrolling list (`scroll.c`) equal to what LVGL would draw: every
  change comes through the display's invalidated areas, but for those told while LVGL draws,
  which only ask how the panel rounds them. Where it is not up to date have LVGL draw. Its
  room goes when a slide needs a surface, after the stills and the offered one.
  Past an end its rows are ground. `gui_scroll_keep()` keeps it through a rest that is not
  the end.
- Keep the stills (`still.c`) free at rest: note a change, draw it only for a finger or a slide.
  No timer stays once they are drawn. They displace nothing and are the first to go.
  Never draw into one that someone else holds (`surface_shared()`). A note may outlive its
  widget: compare the pointer with the page's widgets, never follow it.
- Whoever changes a widget outside the data bridge and the text path, on a page that may be
  hidden, calls `gui_still_changed()` right before. LVGL tells of no change there.

## Verification

Test allocation failure, cancellation between bands, overlapping planes and
repeated scene cleanup. Compare live and captured output at intermediate scales.
When changing row copies or sampling, check odd clips, padded strides, and
the exact opacity steps next to transparency and full coverage in `tests/gui/`.
For stills, `test_still.c` compares each with the page as drawn now after every kind of
change, seen or hidden, and counts what runs at rest: nothing.
For lists on a picture, `test_scroll.c` compares each frame with a list that has none,
and counts the rows drawn.

Review [Composition](../../docs/architecture/graphics.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
