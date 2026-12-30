# Firmware updates and recovery

The [browser tools](../../tools/webota/) communicate through
[link](../../link/include/link/link.h). The watch transport uses Bluetooth.
JBM can replay a simulated peer. [DFU](../../dfu/include/dfu/dfu.h)
processes the incoming protocol and delivers data to a receiving program.
It does so only for a client that the watch's user has allowed, and over an
encrypted [session](link-session.md).

The Bluetooth worker waits for writes, disconnects and provider changes.
Only a subscribed log or remote view needs a periodic update. A write
carries its connection generation so that cleanup after a disconnect can
discard stale fragments and keep the next client's first request.
With `CONFIG_JANUS_COMPANION` JanusOS offers a phone a second service on the same
connection. See [the companion link](companion.md#the-link) for what the two share.
A reply pins the subscribed connection of the same generation until
the notification call returns. Acceptance by the host alone cannot
establish end-to-end delivery. Check the peer's response and the
[connection power policy](power-management.md) during idle transfers.

## Between two programs

A program ends the connection before it restarts the watch or starts another
one. Otherwise the client learns of it from the supervision timeout, four
seconds or more later. Linux also waits up to 20 seconds for the end of a
parameter update it has begun, even after the connection is gone, and opens no
other meanwhile. `link_stopping()` keeps the worker from asking for new
parameters once a restart is due. `link_stop()` lets an update under way finish
and waits, within a bound, for the connection to end. A companion in a session is
told first and has up to 1 s to say goodbye. `link_stop()` is told what comes next: one
of the watch's two programs gets [the client's key](link-session.md#over-a-restart), and
nothing is left for the watch's own firmware or as the watch powers off. With `CONFIG_JANUS_COMPANION` the link
ends like this [before every restart](services.md#before-a-restart), not only the page's.

The watch takes one connection and does not advertise while it has it. A host
can complete a connection for a page that has given up, which nobody then
uses. The worker ends a connection whose client has not subscribed to any
service within 20 seconds, the time of a pairing not counted. The page in turn
tries for longer than BlueZ does (`CONNECT_MS` in
[ble.js](../../tools/webota/src/ble.js)) and leaves nothing half open.

## The page and the gate

The page asks each program that is not the watch's own firmware what it is with DEVICE_INFO, the first
message of every connection. Its flag 0x04 decides the rest:

- Without it the program is one from before the [session](link-session.md). The page sends it what it
  always has, byte for byte, and says in the overview that the connection is not protected yet.
- With it the page makes the session before anything else ([session.js](../../tools/webota/src/session.js)),
  which gives a link of the same kind whose messages are sealed. It asks DEVICE_INFO again over that
  one. Nothing above the link knows which of the two it has.

From version 7 of the answer on JanusOS says in it [which JBM](link-session.md#device_info) is beside it, so
that a page can tell that JBM is out of date without a restart into it.

K is in the browser's IndexedDB ([store.js](../../tools/webota/src/store.js)) as a key no script can read
out, for as long as [keep.js](../../tools/webota/src/keep.js) says, and Disconnect and Cancel throw it
away. So an update asks for one number, over the watch's restarts and a reload of the page.

| What happens | What the page does |
| --- | --- |
| The watch cannot ask yet | Says for how many seconds, waits up to 35 of them and asks again. For longer it ends the connection and says when to try |
| Not allowed, nobody answered, or the link lost under the number | Ends the connection and says why. Only Connect asks again |
| The link lost or no answer before a number was shown, on a connection the page made by itself | Connects again, as after any lost link |
| The page was loaded again and the watch does not know it any more | Says so and shows no number until Connect is pressed: nobody may be there to look at it |
| Flag 0x08, and the watch restarts into its other program | Says at once which name to pick and waits, 10 minutes in an update. It remembers the two devices as one watch and connects to the other by itself from then on, where the browser lets it |
| Flag 0x08, and the link is lost in the middle of a package | Connects to the same device again. The watch has not restarted |

[dump.py](../../tools/webota/dump.py) speaks the protocol by itself and has no session. It says so to
a watch with the gate. The other tools that reach a watch go through the page.

## Follow an update

1. Identify the running program and model. The JanusOS
   [web link service](../../services/weblink/weblink.c) answers identification
   and restart requests. It refuses installation packages. A firmware update
   needs a JBM session.
2. A package can say which watch it was built for, in the section `[janus]` of its
   `ota.ini` ([package.js](../../tools/webota/src/package.js)). Those of a
   [release](../development/release.md) do. The page does not send one to
   another watch. JBM gets the images alone and does not see it.
3. JBM checks the operation against device state, destination regions and
   power conditions. Its [jobs](../../jbm/jobs/) separate backup, RAM loading,
   installation, takeover, self-update and restoration. Every JBM loads
   [a program into RAM](boot-manager.md#a-program-in-ram). That writes
   nothing, so neither the model nor the power is asked about.
4. A successful transfer only establishes receipt. Check the job result and
   persistent state. A newly installed JanusOS must still pass
   [boot selection and confirmation](boot-manager.md).

## Review by operation

| Operation | Evidence to require |
| --- | --- |
| Backup | Expected geometry, complete length, integrity and a readable saved copy |
| RAM load | Correct image placement and handoff, and a program that brings its own resources and leaves the flash alone, as a [RAM image](../development/ram-image.md) of JanusOS does |
| JanusOS installation | Destination slot, shared system image identity and remaining recovery options |
| JBM update | Independent recovery path if the new manager cannot start |
| Restore or takeover | Exact model, origin of the backup, preserved regions and behavior after interruption |

A RAM image and a resource override have different storage effects. The image
writes nothing that outlives it. Replacing a file on the user volume persists
across reboots and updates, and only a build with the resource editor
[reads it](resources.md): one without goes by `/sys`, and leaves the file. A
shared system image can
make fallback to earlier code impossible. Review [storage](storage.md) before
changing installation behavior.

Exercise disconnects, cancellation, malformed lengths, a wrong model and
power loss around each persistent transition on simulated devices. Cover the
browser and receiver together. See [Testing](../development/testing.md).
This guide describes the protocol and contains no device programming steps.
