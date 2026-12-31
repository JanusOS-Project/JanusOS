# Window management

Coordinate the system views, app manager, page manager, root, navigation,
launcher and overlays on the GUI thread.

- Keep runtime admission with AM and page references with PM. Route foreground changes through navigation.
- Root owns strip focus. Launcher owns grid state. Keep both independent of app thread creation.
- Use GUI motion and composition for rendering. Cancel stale work before removing the owning layer.
- Prepare a destination from the press where a tap would open it, and give it up when the press
  turns into a drag. Measure each opening and motion against the
  [performance budgets](../docs/architecture/performance.md), first use and repeated use apart.
- Define a system surface (`wm/settings/`) next to its controller and list it in
  `wm_system_surfaces()`. Navigation, prediction and the launcher treat it as any
  destination and never branch on its kind or name.
- Leave telling a turn of the crown from what a press turns it to the guard behind `wm_input()`
  (`wm/layer/crown_guard.h`). No layer, page or port adds a rule of its own, or a time after a
  press in which it leaves turns.
- Bring what the system itself has to say over the screen from `wm/overlay/`, in the one modal
  slot. An overlay follows a topic, gives way to the power menu, and lights a dark screen only
  through `wm_display_light()`, for something the user has to answer or find now.
- Add what a service has to say as a line in the table of `wm/overlay/alert.c`, with a page in
  `assets/system/`. Nothing else there, or in a service, knows one kind of
  [alert](../docs/architecture/alerts.md) from another. Only one overlay prepares its page at a
  time, as there is one tree built ahead: ask `wm/overlay/panel.h` and the others' `_active()`.
- Have a destination that is nothing without the phone say so with `.needs` in its descriptor. What
  the user sees while it waits is `wm/need/`'s, for all of them alike, and nothing of the
  destination runs then ([the design](../docs/architecture/phone-features.md)).
- Show that something goes on, over every watch face, as an element of `assets/system/signs.xml` with
  a `When` of its topic and the destination a tap opens. `wm/face/signs.c` knows none of them.
- Have what covers all pages (`wm/control/`) load a screen of its own. Build what belongs to the
  pages on `layer_screen()`, never on the screen that is loaded.
- Leave a side press in a panel that waits for an answer: it must neither answer nor lose the
  question. Close only what tells something, or what the user has opened, with either key
  (`wm_input_press()`). What becomes of a press that a layer leaves is a rule of `wm/layer/input.c`.
- Take back what `wm_display_override()` has changed on every way out, the dark among them.
- Put a time of the day or a moment with its day into words with `wm/text/moment.h`, never with a
  format of your own: it has the language, the order of its words and the 12-hour clock.
- Leave telling the power diary what is in front to `wm/usage/`, which looks once a turn of the
  GUI loop.

## Verification

Run `tests/wm/` and the relevant QEMU scripts. Check focus,
foreground, visible layers and retained resources after interruptions.

Review [Window management](../docs/architecture/window-management.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
