# Applications and their lifetime

A catalog entry costs metadata. Opening an application can also cost a thread,
a domain, subscriptions, pages and image storage. These have different owners
and lifetimes. Inspect the [catalog](../../apps/apps.c) and the
[manager API](../../wm/include/wm/app_manager.h) together when tracking growth.

## From registration to activation

1. The privileged descriptor names the entry point, topics, event channel and
   XML pages. The home page is the launcher destination. The optional root page
   declares which view can be placed on the horizontal strip. The strip has the
   watch face first and then, in catalog order, each destination with a root
   page: `main/` makes it of the registered catalog and passes it to window
   management. With no such destination the face is alone on it.
2. Validation checks names, page paths and topic ownership. Registration and
   placement allow the system to enumerate a large catalog without starting a
   thread for every entry. `main/` registers [apps_builtin](../../apps/builtin.c),
   the applications given out, which may be none, followed by the
   [system surfaces](system-surfaces.md), such as Settings, which share the
   descriptor but name a window-management controller instead of an entry
   point and keep their pages under `S:system/<name>/`.
3. Navigation can predict a destination and prepare a page. `am_prepare`
   reserves capacity and may return pending while an old instance is reclaimed.
   An abandoned reservation must be cancelled.
4. `am_activate` starts or resumes the selected app in front. When the front
   changes, the old app can be suspended or admitted to the bounded background
   set if it opted in. System views can run without a foreground app. A
   system surface's row is ready at once, calls its controller's `enter` on
   activation and `leave` when the front moves away, and is never reclaimed.
   A destination that [needs a feature of the phone](phone-features.md) is opened
   without this step while the phone cannot do it. `am_hold` puts it in front without
   a thread and without `enter`, and `am_activate` follows once the phone is ready.
5. After an exit, `am_collect` observes completed handles. A reclaiming row
   cannot start again until collection finishes. Restartable entries must
   initialize their own mutable state, including static storage.

## Follow a tap

The firmware has no application of its own yet. The tests' applications, in
[tests/apps](../../tests/apps/builtin.c), stand in the catalog in their place
in a build with `CONFIG_JANUS_TEST_APPS=y`, on QEMU or a development watch. A
[release](../development/release.md) cannot have the option. The four entries
`hello0` to `hello3` share [source](../../tests/apps/hello/app/) compiled for
each identity. A tap on the counter goes through a page binding to that application's
event channel. `sdk_run` dispatches the `tap` handler on the application thread.
`sdk_publish("main", ...)` updates its scoped topic. A binding on the GUI thread
reads `count` and updates the label. A second page can display the same state.

If the page is correct but the count is stale, check the event name, topic
descriptor, payload size and subscription lifetime in that order. Compare
`am_stats` before and after leaving. A cached view does not demonstrate a
running app. See [Writing an application](../guides/writing-an-application.md).
