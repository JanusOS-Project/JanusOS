# Watch face engine

The engine handles face packages, clock fields, complications, thumbnails
and selection storage. Keep picker navigation in WM.

- Register control schemas before staging. Keep the selected face and
  default available until the root exists. Release catalog and validation
  requests on picker cancel.
- Load the face catalog asynchronously through `gui_faces_load()` (`catalog.c`),
  which stages the directories and `face.txt` files of `S:`, `/user`'s over
  `/sys`'s in a build that reads overrides, on the resource worker and
  publishes atomically. Keep `gui_faces()` and `watchface_known()`
  nonblocking against the published catalog. Reuse the
  catalog's parsed `struct face_meta` when registering faces; stage `face.txt`
  with `gui_preload()` for uncatalogued faces instead of blocking reads.
- Validate unseen faces incrementally through `gui_face_check()` (`check.c`),
  advancing one `view_step()` per GUI turn on a detached off-screen parent and
  discarding with `view_end(..., false)`. Do not disturb the visible face's
  language context, clock or subjects. Cancel validation on picker close and
  yield when foreground card builds or component allocations need resources.
- Handle `face/watchface_set` through `apply.c`. For an untried face, cancel any
  active background validation, stage `face.xml` (and `face.txt` if uncatalogued)
  on the resource worker, and validate incrementally via `watchface_check_begin()`
  / `watchface_check_step()` / `watchface_check_finish()` scheduled with
  `gui_schedule()` (one step per GUI turn) before committing or replying
  `DC_EINVAL`. Serialize concurrent calls with `DC_EBUSY`.
- Create slot and option subjects with the public LVGL constructors. A
  successful registration transfers ownership to the component plan.
- A thing (`complication.c`) is data of a topic, never of one that nobody publishes, and says when
  there is none: the elements then show a dash and an empty amount. How it looks, and how large a
  slot is, belongs to the face. Draw an element again only when what it shows changed: the topics
  behind it are published far more often.
- Use stable package identities. Validate option indices and slot defaults before use.
- Render still face thumbnails incrementally through `render.c` and
  `gui_face_preview()` (`thumb.c`), scheduling one `view_step()` per GUI turn
  via `gui_schedule()` and restoring the active face's text directory before
  every return. Deleting the preview image cancels any pending render and
  releases its component and off-screen tree.
- Keep preview state separate from the active face. Detach obsolete bindings and timers.
- Preserve nonblocking storage access and handle unavailable settings.

## Verification

Run `tests/face/` and picker scripts. Check localization, time rollover,
preview cancellation, persisted selection and missing packages.

Review [Face packages](../../docs/guides/creating-a-watchface.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
