# Control center

What a press of the side key brings over any page, and a finger from below over the watch face.
`control.c` has the screen, the ground, the motions and the layers; each page is a file of its own
behind `struct control_page` (`control.h`).

- Leave what is under it alone. Its screen is loaded in the place of `layer_screen()`; nothing of
  the pages is hidden, covered or moved for it, but what moves is settled before it opens.
- Do the work of a press in steps, and give all of it back when the phase ends: every phase has
  to survive the dark, another layer on top and a second press. `closed()` and `ready(false)` are
  the only two ends.
- Leave the build of a page to whoever else has a panel to build (`others_build()`): there is one
  tree at a time, and a question that comes meanwhile goes first. Leave the flashlight for one, too.
- Treat a finger near the lower edge of the face as a key that is down (`near()`), and let go of what
  was made ready for it if it does anything but go up. Answer `GESTURE_LATER` until the face has its
  still and the ground can be drawn, then `gesture_retry()`.
- Have a finger wait for nothing more than that. What else there is to draw comes as the sheet does,
  the ground's rows with the page's they are behind (`ground_wanted()`).
- Hold the motions of the pages whenever pictures of them are drawn, from the key down on
  (`enter()`), and let them go on as soon as nothing is left to draw: a key may stay down.
- Draw the two stills of a motion one after the other, never in turns until both are done: with
  little memory each takes the other's place.
- Have an application's page there (`nav_ahead()`) before anything under the center is touched for
  it. What does not come leaves all as it was, with a notice, and never another page.
- Keep one page from knowing another. A page asks for something in `show()` and gives it back in
  `hide()`, which comes once for each, whatever ends it.
- Show what a service says. A tap shows at once and asks; the answer, an error or silence decides
  (`home.c`, `brightness.c`). Never keep a state of one's own for what a topic has.
- Leave without a timer while the center is closed or the screen dark.
- Put a new page into the table in `control.c`, its XML into `assets/system/control/` and
  `assets/CMakeLists.txt`, and its texts into every language pack.

## Verification

Run `janus.wm.control` and `janus.wm.control.use` (`tests/wm/test_control.c`), and
`qemu_control_center`, `qemu_control_quiet` and `qemu_control_motion` for the whole firmware. Add a phase or a page to the
states that the dark ends in `darkens()`. On the watch, run the `daily_pages` and `daily_speed` step
tables, and give a new page of the center its rows in the first.

Review [The side key and the control center](../../docs/architecture/control-center.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
