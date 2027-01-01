# Settings

Settings is a system surface: a launcher destination without application code.
Its descriptor and controller live here and run on the GUI thread; the app
manager calls `enter` when it becomes the foreground and `leave` when the
foreground moves away.

- Keep the destination name `preferences`. The settings service owns the
  `settings/` topics, and a destination's topics are named after it.
- Keep its pages under `assets/system/preferences/` (`S:system/preferences/`).
  Catalog validation rejects a page outside that directory.
- Translate the title through `@settings.*` keys in every system language pack.
- Work through the data center and the GUI; besides them use only the descriptor
  types of `apps/` and `runtime/`, the notice and the log. Read services through state topics and
  change them through commands with bounded, cancellable replies. Never block in
  `enter` or `leave`; drop pending edits in `leave`.
- Take a page's actions from the event topic `preferences/ui`, subscribed to from
  `enter` to `leave`. Let a newer change of the same value cancel the one still
  waiting, and cancel it in `leave`. Cancel a call whose reply closes the page in
  `page_closed` too. When a change fails, leave the page alone and
  say so with `notice_show()`, in at most about 24 Latin letters, a line of it.
- Give a page over the root the title bar of `about.xml`, with its title alone
  changed, and its row the markup of the About row in `general.xml`. Keep the list
  clear of the panel's rounded corners at both ends. Its scroll indicator comes by itself.
- Put what is looked up or set once on `general.xml` and what is about the body on
  `health.xml`. A row in `root.xml` is for what is wanted often: give it the markup of the rows
  there, a symbol on a round tile of its own color, white on it at 4.5:1, and no chevron. Add
  each new row to the tables of `tests/wm/test_rows.c`.
- Go no deeper than three pages over the root, which is all the page manager opens.
- Keep what cannot be taken back on a page of its own, as `forget.xml` has it, with Cancel.
- Bind values to topics in the page. Do not copy a topic through the controller.
- Let the mark of a choice follow the service, as on the Language page: a tap moves it only
  once the change is made. Keep exactly one mark.
- Keep an edit of several values in a state topic of Settings' own, as `datetime.c`
  does, published once a change. Drop it in `page_closed`, which comes before `leave`
  or after it. Leave the calendar and the time zone to the time service.
- Keep what a page shows itself by, if it is made of several topics, in one value of such a
  topic, as `automatic.c` and `language.c` do. Close a page that such a value leaves
  without a reason with `pm_close()`. Turning `settings/time.automatic` and
  `settings/locale.automatic` back on without a phone, and dropping a phone's language, is
  the companion's (`companion/feature/no_phone.c`): never do it here.
- Send a chosen language and `automatic` 0 in one command while a phone is known
  (`phone_known()`), and the language alone without one.
- Change one field of a setting by a line in the table of `change.c`: a switch, a choice from
  a list, a bar. Do not write a second reply, time-out or notice for it.
- Open `daytime.xml` for any time of the day, with a line in the table of `daytime.c`. Say on
  the page that a value cannot be, before it is sent.
- Leave what Do Not Disturb does to the [quiet service](../../docs/architecture/quiet.md).
  Make every text with a moment in it by `wm/text/moment.h`.
- Leave the look of a `Switch` to the loader. Give the whole row the tap, and move the switch
  before the service has replied.
- Add a surface to `wm_system_surfaces()` in `wm/start/surfaces.c`. Never add a
  condition on this destination to navigation, the launcher or the app manager.

## Verification

Run `tests/wm/` for catalog validation, launcher placement, the app manager
rows, this controller, its pages and the rows that open them. Run the `qemu_launcher_settings` CTest for
opening and leaving Settings, and `qemu_settings_about`,
`qemu_settings_datetime`, `qemu_settings_time_set`, `qemu_settings_automatic`,
`qemu_settings_language`, `qemu_settings_language_phone`, `qemu_settings_daily`,
`qemu_settings_quiet` and `qemu_phone_panels` for its pages, `qemu_targets` for a new page, and `qemu_link_whole_automatic` and `qemu_link_whole_language`, of a build with a
radio, for the switch and the language with a phone. On the watch, run the `launcher_settings`, `settings_about`, `settings_datetime`,
`settings_language` and `settings_quiet` step tables (`tests/support/steps/`), and `settings_time_set`,
which sets the watch's clock and puts it right, as
[testing](../../docs/development/testing.md#a-table-that-sets-the-clock) describes.

Review [Launcher destinations and system surfaces](../../docs/architecture/system-surfaces.md)
and the [repository instructions](../../AGENTS.md) when changing this contract.
