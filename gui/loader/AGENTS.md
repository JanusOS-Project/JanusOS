# XML loader

Follow the [page grammar](../../docs/architecture/ui-format.md) for Janus
XML. Keep renderer types out of the format. Parse staged bytes on the file
worker and construct live objects on the GUI thread. Keep file staging
and revision handling behind the resource interfaces.

- Keep parsing and validation in [source](source/AGENTS.md). Its target cannot
  include LVGL or Zephyr headers. Use a stage lease for each live view.
- Keep presentation mapping in `paint.c`, control behavior in `controls.c`,
  shared font faces and views in `fonts.c` and scope lifetimes in `plan.c`.
  A `When` on an integer subject binds with `lv_obj_bind_style()`; one on a
  string subject uses `paint.c`'s observer, whose copy of `equals` goes with
  the object. An integer subject with a text `equals` fails the build.
  Keep crown targets in `crown.c`: it alone sets `LV_STATE_FOCUSED` in a
  loader tree, and every object the loader builds stays out of LVGL's click
  focus. Keep a tree's crown state on its root and free it with the root.
- Ask for pulses through `gui/ticks.h`, as the picture passes a mark, by `crownHaptic` and
  `crownHapticEvery`. Never ask as the input comes in.
- Move a `Picker`'s options in `wheel.c` alone, by crown and finger, and select one with
  `wheel_show()`, never with `lv_roller_set_selected()`: the roller does not know of the
  position between two options.
- Keep a range `Picker`'s bounds with its object, and read a `Picker`'s
  value through `plan_picker_value()`, never through the roller's index.
- A plan releases its views and faces after its last tree. Finish every builder with `view_end`
  even on cancellation. Only a complete tree can become visible.
- Resolve event names and page links in the correct app context. Attach a control's
  `close` after its actions, so that a tap publishes them before its page is closed.
- Let an element that takes taps show a finger. `press.c` gives it the default pressed look as
  the finger goes down on it, unless something names a pressed color for it or it is as large
  as a page, and the size of `pressedScale`. Change the drawing alone there, never the layout, and
  leave no style behind at rest. Leave a `Picker` to `wheel.c` and a `Slider` to `slider.c`.
- Draw a value as a shape by the object itself (`shape.c`, `bars.c`), with `layer->opa` and
  `shape_color()`. Invalidate only what differs from what was drawn, after `gui_still_changed()`.
  Move it only on a page in sight.
- Move a `Slider`'s value in `slider.c` alone. Whoever hears of a new value may delete the object, so
  tell it last. Tell the last one however the movement ends: a lift, a reset, the dark, a deletion.
- Look a bound name up with `plan_bound()`, which says in the log why a page cannot have it. A series
  is for `Bars`, and nothing else takes one.
- Name what takes taps with `gui_target_set()` in `controls.c` alone, so that a tap beside it
  reaches it ([targets](../../docs/architecture/graphics.md#targets)). Never enlarge an element
  with `lv_obj_set_ext_click_area()` for that.
- Move what scrolls under the crown, and anything past its ends, in `scroller.c` alone
  ([the design](../../docs/architecture/input.md#how-content-moves)). `scroller_by_design()`
  says what has a scroller. Attach it before anything that listens to `LV_EVENT_SCROLL`,
  which then sees the content where it ends up. Put the content somewhere last in a
  function: whoever hears of it may delete the object.
- Keep the scroll indicator in `indicator.c`, its look in the constants at its top, and no
  attribute for it but `scrollbar="off"`. It is drawn by the object, over its children, with
  LVGL's own bar off. While the content moves it invalidates nothing, as LVGL draws the
  object again anyway; else its track alone. Nothing runs while it does not show; its
  animation goes with the object, and with the screen leaving on.
- Give a `List` or `Scroll` that runs down to `gui_scroll_picture()`, and no other object.
- Preserve diagnostics for invalid XML and clean up partial registration on errors.
- Release staged resources when a request changes or its owner disappears.

## Verification

Test missing files, invalid bindings, unknown page names and a valid retry.
Exercise incompatible versions, bounded parsing, cancellation and retry.
Check that replacing a resource invalidates the intended view.
After changing a shape run `test_shapes.c`, which compares the panel with the page drawn as a whole
after each change, and after changing a `Slider` `test_slider.c`. The pages that have one are compared
after each frame of a turn in `tests/wm` (`panel.h`).
After changing how content moves run `test_scroller.c` and `test_indicator.c` in
`tests/gui/`, and compare the turns of the [step tables](../../docs/development/testing.md#step-tables-on-the-watch).

Review [Resource staging](../../docs/architecture/resources.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
