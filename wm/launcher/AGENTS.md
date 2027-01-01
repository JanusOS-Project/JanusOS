# Honeycomb launcher

Keep grid geometry in the model, rendering in the icon helpers and input
coordination in the launcher. Standby captures are disposable.

- Intersect icon bounds with the compositor clip before testing occlusion.
  Keep renderer layer details out of the grid and its standby painter.
- Open the grid at its home place, with the watch face's icon in the middle. Once a page grows out
  of an icon, the grid rests with that one in the middle (`hold_grid()`), and the page closes there.
  Show destinations of the catalog only: no icon stands for something that does not exist.
- Place icons by the grid's rule for any number of them (`honey_init()`), never by a condition on
  how many there are. A group that is seen whole rests with one icon in the middle
  (`honey_rest_with()`): whatever moves it, let `restore_grid()` or `honey_bound()` take it back.
- Ask `honey_target()` what the crown opens: the icon nearest to the middle is not always it. A press
  goes to the watch face from anywhere, as a tap on its icon does.
- Take the crown only through the menu layer's `input` handler and the
  `nav_menu_ops` registered with navigation. Ports and other layers never
  call the launcher.
- Use crown phases for continuous motion, through `gui/follow.h`. Distinguish focus movement
  from activation.
- Do the menu's press whatever the grid is doing: a turn may really be going on. Never spend a
  press on ending a zoom, a drag or a slide. What a finger turns the crown by as it presses never
  gets here: `wm_input()` keeps it back. Take a launch back by a whole detent, never by a single
  phase.
- Give every motion and every wait its end in `settle_once()`: what comes over the menu, and an
  application launched unseen (`menu_launch()`), need the menu at rest at once, where it was going.
- Leave the grid through `restore_grid()`, or `rest_grid()` where it is not seen: both also end
  what is left of a turn, which a launch can take over before the grid has moved.
- Slide an off-center selection while the destination prepares, also in a group that goes back to
  its place afterwards: the slide is the first answer to the finger. Do not
  reveal it before both the slide and capture finish. Test a reversal
  during the slide and another while the circle grows.
- Wherever the grid comes to rest, name the page the crown would open (`expect_target()`). Build
  nothing for it. Let a picture that comes late start as large as the icon.
- Keep circular previews aligned with the selected icon. Reuse navigation transactions on reversal.
- Open and close on the captured grid, the last frame included, and thaw it
  after that frame. If the viewport or the drawings have changed since the
  capture, paint the grid live instead.
- Warm icon tiles offscreen. A cache fill must leave the displayed tree
  and its damage region unchanged. Run the WM registry test for this case.
- Keep standby content of the grid at its home place alone, as each opening starts there. Drop it
  when `launcher_artwork()`, which changes with the minute and the language, no longer matches.
  Drop a cached icon tile in the same cases. Whatever else a drawing comes to show changes it too.
- Paint the grid and list its tiles from the same walk over the icons. One icon in view
  without a tile takes the whole moving grid back to drawing icon by icon: keep a tile for
  each as large as an icon gets, and make the clock's anew before the frame that needs it.
- Shrink an icon from its tile only while the grid or an app over it moves.
  Never magnify one. Every icon at rest, and in a capture, is as painted at its
  size. `refr_start()` repaints the whole grid on both changes: start and stop
  a motion through its `gui_motion`, and leave that repaint to it.
- Draw all of an icon in proportion to its radius, its letter or symbol too
  (`launcher_letters()`). Icons change size as the grid slides, and are shrunk from images
  of them: a part with sizes of its own jumps.
- Add a drawing to the symbol table in `icons.c`, never a condition on a destination.
  An unknown symbol draws a letter tile from the translated title.

## Verification

Run launcher scripts for tap, crown, interruption, home, nested return and Settings.
Inspect intermediate frames for stale corners, blank flashes and clipped edges.

Review [Launcher behavior](../../docs/architecture/window-management.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
