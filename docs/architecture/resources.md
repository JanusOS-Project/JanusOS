# Resources and overrides

The build packages [assets](../../assets/) into a system image. The GUI reads
logical `S:` paths through [the filesystem adapter](../../gui/zephyr/sysfs.c).
For example, `S:apps/counter/main.xml` is `/sys/apps/counter/main.xml`, or
in a build that reads overrides `/user/apps/counter/main.xml`, if that is there.

Only a build that puts resources on `/user` reads them there: one with the
[resource editor](../../services/include/services/resources.h)
(`CONFIG_JANUS_RESOURCE_EDITOR`), which no release has, and a
[RAM image](../development/ram-image.md#the-volume), all of whose own are
there. `CONFIG_JANUS_RESOURCE_OVERRIDES` follows from these two, and every
reader asks `resource_overrides()` in
[path.h](../../resources/include/resources/path.h). For any other build
`/sys` is all there is. Resources on `/user` are then of another build, maybe
of a format this one does not read: with a watch face of that kind a new
JanusOS would show the recovery screen and never confirm itself. So they count
as absent and stay as they are, and the log says so once, as `/user` is
mounted. What follows about overrides is about the builds that read them.

Application, system and watch face pages use [Janus XML](ui-format.md),
version 2. A version mismatch in an override is a load error. Use
`gui_preload_error(owner, &line)` before releasing the failed request to
distinguish incompatible documents, parser errors and unavailable files.
The implementation has no second page parser or unstaged XML path.

## Resolution rules

- Use relative paths within the roots in [path.h](../../resources/include/resources/path.h).
  Reject invalid segments before joining paths. Keep settings and temporary
  files outside this namespace.
- A missing override or an unavailable user volume permits a base lookup:
  only `-ENOENT` from `/user`, which `fs_open()` also returns when `/user`
  is not mounted. Any other error opening an override, an I/O error or a
  directory at the path, fails that lookup on the resource worker and on
  drive `S:` alike, with a warning naming the path; the base file never
  stands in for it. Directory enumeration merges the two trees and hides
  duplicate names.
- An open file continues reading the version it opened. Publish replacement
  bytes atomically and notify through `resource_changed`. New lookups and
  revision-sensitive caches can then see the replacement. A live widget may
  still own an earlier decoded image. Storage counts a revision too when it
  mounts a `/user` that has files to stand in for the system's, and when it erases
  one, but only in a build that reads them there. Do not count one when nothing has
  changed: the pages that are open keep what they have staged, and the next page
  stages all of it again beside that, for which the budget has no room.

## Fonts

Font families are directories of `/sys/fonts/`, one per family: its `.ttf`
files, its licence and `family.txt`, which the build generates from the
family's `family.in` and fonts with `tools/gen_font_family.py`
(`cmake/janus_sys.cmake`). `family.txt` records each file's weight, `tnum`,
scripts and TinyTTF's vertical metrics, under 1 KiB a family whatever its
number of glyphs, as the resource worker stages and parses it within the
staging budget; faces find glyphs through `cmap`. Each file's exact code point
ranges go to `coverage.txt` in the build directory (`font_coverage/`), which
only the font check reads and the image never holds. The generator rejects a
file TinyTTF cannot draw or staging cannot stream.
`/sys/fonts/stack.txt` maps scripts to families and `/sys/fonts/styles.txt`
holds the text styles; system packs declare `lang.scripts`.

The [font catalog](../../gui/fonts/) reads these from buffers into an
immutable catalog. A watch face's own families, then `/user/fonts/`, then
`/sys/fonts/` are its sources: a family replaces the one of the same name
in a later source as a whole, and a `/user` stack or styles file replaces the
system's whole. A page never names a font file: the resource worker reads
the catalog (`gui/zephyr/font_catalog.c`), resolves the page's fonts and
stages their files as dependencies of the page's request, as described under
staging below. See [fonts and text](text-fonts.md).

## Languages

The system's language packs are `/sys/lang/<code>.txt`. With the first of
them the build puts `/sys/lang/index.txt` on the image, the list of the
languages for the pages: a [`Repeat`](ui-format.md#repeated-rows) source
with one item a pack, sorted by code, with the fields `code` and `name`, the
pack's `lang.name`. `tools/gen_lang_index.py` makes it at build time
(`cmake/janus_sys.cmake`), and it is in no source tree. The generator
rejects a pack without `lang.name`, one whose file name is no language code
(1 to 7 of `a` to `z` and `-`, as `settings/locale` takes), and a name a
page would not show as it is: one with a control character or a brace, or
that starts with `@`. A pack under `/user/lang/` replaces the system's of its
language, but is not in the list until an `index.txt` there names it.

## Staging and memory

Call [gui_preload](../../gui/include/gui/preload.h) from the GUI thread with a
stable owner identity. Repeat the call to poll. The request covers the resource
and direct XML dependencies. Use `gui_preload_folders` to stage merged
subdirectory names on the same worker and `gui_preload_data` to borrow the
NUL-terminated bytes of a completed non-streamed file. On the next poll, a
change of path, resource revision or language supersedes the owner's request.
Handle loading, ready and failed states explicitly. Call `gui_preload_release`
on completion or cancellation.

After `GUI_READY`, register the plan on the GUI thread. A page can have two
ready requests at the same revision while the language changes. For a new plan,
`stage_document()` must match the page path, requested revision and current
language. If no ready document matches, it returns no document or lease.
The caller can stage the page again. Ordinary file lookups still share
dependencies by path and revision across languages.

A version 2 page's request also stages the system packs of its language and
English, reads the font catalog with them (a face's `face.xml` with the
face's own families first), and resolves each `Font`, each distinct text
style and the root's default once. Every file of every list is a shared
dependency of the request. A family taken from `/user` must have each of its
files on `/user`; one missing there fails the request rather than falling
back to `/sys` (`font_catalog_member()`). The lists, with their paths
copied, are one block charged to the request and freed with it. The catalog
itself stays with the worker for the next pages, as [Fonts and
text](text-fonts.md#keeping-the-catalog) describes. `stage_fonts()` lends the lists on
the GUI thread through the document's request lease. A catalog or
resolution failure fails the request: `gui_preload_error()` returns the
catalog's message with the declaration's line, or line 0 for a fault in a
catalog file, whose path the worker logs. The staging ledger attributes the
catalog's and the lists' bytes to the request (`catalog_bytes`,
`font_list_bytes`).

The source a [`Repeat`](ui-format.md#repeated-rows) names is staged the
same way, as a shared dependency of the page's request, before the fonts
are resolved. The worker expands the parsed page with it, and the copies
are charged to the request with the parsed source (`parser_bytes`). A
source that cannot be staged fails the request with `resource unavailable`
at the `Repeat`'s line. The source is released with the request, or after
the plan's lease when the request succeeds.

An existing plan's lease keeps the parsed source and its staged dependencies
alive across a language change and after the requesting owner leaves.
Release the plan after the last view and its bindings. Large
streamable fonts index exact outline ranges for decoded text and the active
language packs, which are read [once for all pages](#shared-staging). Later text
uses a separate evictable outline list. A font
with tables after its outlines must fit entirely in the staging budget.

Predict expensive reads when navigation gives a useful hint. A launcher
viewport, decoded icons, staged files and compositor surfaces consume separate
budgets. Inspect `gui_preload_stats` and launcher cache statistics together.
Pages get fonts from the font manager in `gui/loader/fonts.c`, which opens
each face through `gui_sys_create_font()` on the GUI thread. Each successful
create call must leave one new S: cursor. Its address identifies that font
until close, without inspecting TinyTTF's private descriptor. Separate
sizes, and pages staging the same file, share an immutable backing when the
revision and staged file match. A promoted font keeps a backing of its own.
Destruction removes only that cursor. A font backing holds an entry lease
on the staged file, not a request, so a face can outlive the page that
staged its file without keeping that page's request, document or slot. The
final close releases the lease even if the page owner has already gone.
See [graphics](graphics.md#fonts) for faces and views.

Measure first use, cancellation, replacement and eviction. A cache hit for XML
alone says little about glyph reads or the cost of building the view.

For broken resources, compare the logical path, packaged file, active override
and revision before rebuilding the firmware. See [Storage](storage.md).

## Shared staging

Requests share staged dependency files. All requests that name a file at the
same resource revision reference one staged copy, so the budget holds each
font index once however many pages use it. The first request reads the whole
file, or for a streamable font larger than `CONFIG_JANUS_STAGE_FONT_KB` the
tables before `glyf`. Later requests
take a reference and never read it again. An absent optional file is shared
the same way. A new revision stages a separate copy. The request's own file,
which carries its document or the bytes `gui_preload_data` borrows, and a
font promoted from a direct handle stay private. Each request keeps its own
document, language, diagnostic and cancellation.

The outlines that text needs of a streamable font are read once for all requests
that name the file at one revision, and stay in memory after the last of them. They
are in **sets**. A set belongs to one staged file, so to one font, weight and
revision, and to one language. Under those of every language is one with ASCII and
the text of the English pack, which every language falls back to. Another language
has one on top of that with what its own pack needs besides. A page whose own text,
or whose face's pack, needs an outline that is in none of these adds a set of just
the missing ones. A page in the system's packs therefore finds all of its outlines
there, and opening it, also for the first time, reads none.

The worker makes a set, reserves it whole and reads its outlines in the order of the
file. Its index never changes, and a counter says how many outlines are there, so the
GUI thread reads those without a lock while the worker reads on. A request is ready
once its sets are complete. A second request that needs one that is still being
read goes on with it where the first one stopped, and so does the next one after a
request that was cancelled: no outline is read twice or lost. The worker reads eight
runs of outlines in a turn, about 10 ms, and then takes what else it has been given, so
that a page whose outlines are there does not wait for one whose are not.

`gui_preload_ahead()` has the sets of the language read before a page needs them, for
the fonts of all text styles. `main` calls it after the first frame. It is done then and after
each change of the language or of the resource revision, once the worker has nothing
else to do, a file or eight runs at a time. A change while it runs cancels it and starts it
over for the new one.

Only the GUI thread takes a set away, and never one that a request uses. The sets of
another language or an older revision go as soon as nobody uses them. The others go
when room is needed: `stage_trim()` lets go of all that nobody uses, for
a request that does not fit the budget or the heap and in `font_trim()`. A file with a
prefix goes with the last set, request or lease that holds it. What did not fit ahead is read by
the page that needs it. At most eight sets of pages' own text stay on top of each other
without a request.

There are two kinds of lease, both closed with `stage_close()`. A request
lease, from `stage_open()` or `stage_document()`, holds its request, with
its document and outline sets, and the file. A plan's document lease is one. An
entry lease, from `stage_open_entry()` or `stage_promote()`, holds only the
file: its prefix, its handle and the outlines its sets and the
recent list have. Font backings use entry leases. A page's text stays
readable through its own request's sets, which its plan's document lease
keeps. A glyph that is in no set goes through the recent list:
`stage_glyph()` queues it, the label waits and is refreshed when it
arrives. An outline of the recent list that a new set has too is freed. A queued glyph read also holds only the file. Only the font
manager's faces probe glyphs before TinyTTF reads them. A reader without
that path, such as a TinyTTF font created directly on `S:`, gets zeros for
an outline that is not staged; sysfs logs the first such read of each file
and `gui_preload_stats` counts it in `fallback`.

The worker frees a file and closes its handle when the last reference goes.
Only the worker drops a request's reference. When closing an entry lease or
a finished glyph read would drop the last reference, the GUI thread links
the file on a reclaim list and submits a work item instead, so a file is
never freed or closed on the GUI thread and never while a read for it is
queued. `gui_preload_stats` counts such a hand-over as pending until the
worker has made it. `gui_preload_settled()` tells whether the worker has
finished every request, cancellation, release and glyph read it was given.
Work that waits for the GUI thread does not count: a result the owner has not
observed yet, a resubmission after a budget failure and a finished glyph read
not yet adopted. A test can wait for it without running the GUI thread. A file kept only by an idle font face stays shared: the next
request that names it takes a reference without reading the prefix again.

What is kept for later must not cost a page its staging. When the worker's reservation for a
request does not fit the budget, or the heap, it marks the request and gives back what it has staged
for it, so that the next one has that room; file, parse and cancellation failures leave
the mark clear. When the owner next polls the failed request and another one has gone since
it was submitted, there is room, and it is submitted again. If not, the GUI thread
calls the reclaim callback registered with `stage_set_reclaim()`, once for a request. The
font manager registers one that trims every idle face and every outline set nobody uses, and reports
whether there were any. Before it is
submitted again the slot is cleared on the worker, after the released files,
for the same owner, path, revision and language. The owner sees
`GUI_LOADING` throughout and `gui_preload_stats` counts each retry. A failure
with nothing left to release is final and `gui_preload_error()` reports
"staging budget exceeded".

The outlines of the packs in three weights take 26 KB in English and 188 KB in Chinese, beside
92 KB a weight for the tables before them. With the system's pages, a slide's neighbours and the
control center 783 KB of 1,280 KiB (1,311 KB) are staged at most in Chinese, also as
the language changes. `qemu_first_start_zh` says how much it is. A new character in the packs takes
0.7 KB of that, its outlines in three weights.

`CONFIG_JANUS_PRELOAD_KB` is that limit. Nothing is reserved for it: what is staged
comes from the heap, block by block. With a page over Settings, the launcher
under it, the control center over it and the budget used to its last byte the
heap of the simulator has 5.2 MB in use at most, also as one track of
[Now Playing](now-playing.md) follows another, when there are the pictures of two
covers. The watch's is 6.6 MB.
`qemu_staging_full` holds that, and what follows when nothing is left: a page that
does not fit does not open, the log says so, and it opens once there is room.

`gui_preload_stats` counts each staged file once. With
`CONFIG_JANUS_PRELOAD_LEDGER`, `gui_preload_ledger()` and the simulator's
`gui staging` command list each staged file once with its references, its
entry leases, prefix, outline sets (their number, outlines and bytes) and evictable outline bytes,
and each request with its parser bytes, font catalog and lists and referenced files. The categories
add up to `used`. Its first line counts the outlines read since the start, and `nand` the pages of
the simulated NAND: a page opened again must read none of the first and few of the second. `gui staging hold BYTES` takes what is left of the budget but for that many bytes, for a
test, and `gui staging hold off` gives it back. Without the option the ledger compiles out.
