# Janus Boot Manager

JBM is a separate Zephyr application. [Startup](../../jbm/start/) checks
the device and boot state before deciding whether to enter a recovery session
or transfer control. [Shared boot code](../../boot/) defines records, image
placement and selection for both programs.

```mermaid
flowchart TD
    A[Read boot state and records] --> B{Recovery requested?}
    B -->|Yes| R[Recovery session]
    B -->|No| C{Eligible image?}
    C -->|No| R
    C -->|Yes| D{Failure limit reached?}
    D -->|No| E[Account for attempt and start image]
    D -->|Confirmed| R
    D -->|Trial| F[Abandon trial and reconsider candidates]
    F --> C
    E --> G[First frame and settle interval]
    G --> H[Clear failed starts and confirm trial]
```

This is the [JanusOS slot decision](../../boot/include/boot/select.h).
Earlier checks can also force recovery. Among eligible images selection favors
the latest prepared image. A slot requiring an overwritten system image cannot
be assumed usable. Failed attempts are counted per slot.

## Handoff and recovery

The selected image must fit its [memory window](memory.md). JanusOS reads the
handoff and boot history. [Confirmation](../../services/confirm/confirm.c)
waits for the UI and configured settle interval. A RAM launch does not confirm
an installed slot. A JanusOS built for it, a [RAM image](../development/ram-image.md),
does not write the flash at all. Any other program can.

The [session](../../jbm/session/) coordinates the front end and jobs. A menu
item's visibility depends on the detected state and enabled capabilities.
Inspect the model, record, ownership, battery checks and build configuration
when an action is missing. Keep checks in [guards](../../jbm/guard/) and the
operation itself even when the UI disables the action.
A release's [debug variant](../development/release.md#which-file-for-which-watch)
logs more of each job's steps and where a call of the flash failed.

A JBM that another one loaded into RAM opens its menu. Whoever sent it is
there to use it, and a JanusOS that starts without a word would hide it.

The recovery session needs the web page. JBM advertises first and says that it
waits for the page. The menu opens as soon as the page is there and
[allowed](#who-may-connect).

Reading the installed JanusOS back takes seconds, as `/sys` is tens of
megabytes. A silent start reads it first, since that image is about to run.
The menu does not wait for it. The [session](../../jbm/session/menu.c) reads a
piece at a time while it waits for the page and between two looks at the menu's
answers. "Start JanusOS" keeps its place from the first and takes a press once
the image is known to be whole. If it is not, the other slot is tried, and
without one the button goes. An install drops the search, because it changes
the slots and `/sys`, and begins it again when it ends in the menu. A program
coming into RAM pauses it. The web page learns of it from the view
([dfu.h](../../dfu/include/dfu/dfu.h)).

The panel is an OLED and wears where it shows the same picture for long. After
`CONFIG_JBM_SCREEN_REST_S` with nothing new to show and nobody at the watch it
goes dark ([rest.h](../../jbm/front/include/jbm/front/rest.h)). A press, a turn
of the crown, a touch or a new screen lights it. Screens that say not to turn
the watch off stay lit, as a dark watch looks turned off. The web page keeps
seeing JBM's screen throughout.

The touch controller has its supply from the panel, and a reset without it does nothing. So JBM
starts the controller's driver once the panel is up, and before it looks for the watch's model, which
may take seconds ([wake.c](../../jbm/start/wake.c)). A silent start starts neither. With no panel the
touch stays off, as nobody sees what there is to press. The driver reads the controller all the time,
also while the screen is dark, and a finger there lights it and presses nothing. A controller that does
not answer, answers nonsense or holds its bus stops nothing. The log says so once, the driver tries
again by itself, and the keys and the web page are there without it. Before JBM starts another program
it stops the driver, as no reset would end a transfer that is under way. `CONFIG_JBM_TEST_TOUCH_UNSEEN`
has JBM start the touch controller without a panel too, for a test on a board that has neither.

## The watches a JBM serves

JBM tells a watch by the name its own firmware has for it ([model.h](../../jbm/watch/include/jbm/watch/model.h)).
It knows three: the HK10 Pro Max, the Pro Max+ and the ULTRA3. But a JBM installs only on a watch whose
screen it can drive, as on another its user would stand before a dark one. The ULTRA3's panel is not the
other two's, so there are two kinds of JBM. The board it is built for says which one it is
([Kconfig.watches](../../jbm/Kconfig.watches)), and a build for a watch has no other choice:

| Option | On for the board | Installs on |
| --- | --- | --- |
| `CONFIG_JBM_SERVES_PROMAX` | `hk10promax/sf32lb525uc6` and its variant `plus` | HK10 Pro Max, Pro Max+ |
| `CONFIG_JBM_SERVES_ULTRA3` | The variant `ultra3` | HK10 ULTRA3 |

The simulator's JBM serves all three. Turn an option off there to see a JBM on a watch of the other kind.

A watch whose name JBM knows and which it does not serve is to it a watch it does not know, in all that is
said of one below. Nothing is installed on it, its [charger](#the-charger-of-a-watch-jbm-does-not-know) is left
alone, it is [not powered off](#powering-off-a-watch-jbm-does-not-know), JBM stays there once a client was
allowed, and the way back to the watch's own firmware is as ever. The web page is told `unknown`, beside the
name the watch has for itself. Only the reason is another one. The menu, the web page and the log say, for
example, "HK10 ULTRA3 needs a boot manager of its own."

## Back to the watch's own firmware

Until JBM begins to [take the watch over](#taking-the-watch-over), the watch's own firmware is still in
its other slot, and going back to it is one change: the backup table's block, pointed at that slot. Two
roads lead there.

- **The restore the user confirms**, in the menu or on the web page. On a flash JBM writes, with a backup
  table that reads and agrees with the one at 0x0, the session checks the watch and writes the table
  itself ([restore.h](../../jbm/jobs/include/jbm/jobs/restore.h)).
  Once the boot record has anything begun, no slot is gone back to. Before that JBM has written none,
  wherever the watch has its slots.
- **The way back of a JBM that did not come up**
  ([fallback.h](../../jbm/start/include/jbm/start/fallback.h)). Each start is counted in the retained
  boot state before any driver runs, and the count is cleared once a client is allowed. The start after
  `CONFIG_JBM_START_LIMIT` such starts writes the table before it brings anything up
  ([early_back.c](../../jbm/start/early_back.c)). With the defaults, three starts that wait
  `CONFIG_JBM_PAGE_WAIT_S` each make about half an hour until the watch's own firmware is back.

Some watches have a flash chip JBM's driver does not know, or
[no table of bad blocks](storage.md#a-chip-without-a-table-of-bad-blocks). Such a flash is
[only read](storage.md#flash-chips-the-driver-does-not-know), JBM installs nothing on it, and its menu
has the backup, the restore and the restart, and [powering off](#powering-off-a-watch-jbm-does-not-know) if
JBM has taken the watch over. There the second road is the only one. The
confirmed restore writes nothing: it sets the count to the limit and restarts the watch, and the next
start goes back with all its checks. So one piece of code writes such a chip, and that one block of it.

A backup table that is torn, or does not agree with the one at 0x0, takes the same road on any chip. JBM
does not read such a table, but the boot loader may still go by it, as it does not look at the ECC. The
table that reads then names a slot JBM may not be in, and only the way back can tell which one it is in,
by JBM's own bytes. A client that is let in between the confirmation and the restart changes nothing.

If a check fails, nothing is written, the start goes on, and the menu says why ("Not restored: ..."), on
the watch and on the web page. Whoever was allowed before has to be allowed again after that restart.
A watch that is taken over has no way back to its own firmware, and its menu does not offer one. Neither
does that of a chip which does not tell its size.

On a watch JBM installs nothing on, an unknown model or a flash that is only read, somebody may want to
work for days, with programs in RAM. Once a client was allowed there, a bit of the retained boot state
([state.h](../../boot/include/boot/state.h)) says so, and JBM stays: its later starts wait for the web page
without an end. Such a start still counts for as long as it waits. Only an allowed client, or leaving for a
program, clears the count. Having been up for some time does not. So a JBM that hangs, crashes, has no
Bluetooth or is reset three times, with nobody let in between, gives the watch back as before. JBM never
sets the bit on a model it installs on or on a watch it has taken over, and clears one it finds there. It
goes with the way back, and it is lost with a flat battery: JBM then waits for its time again until a client
is allowed once more. Nothing of it is in the flash. JBM leaves the
[charger of such a watch](#the-charger-of-a-watch-jbm-does-not-know) alone.

The way back is worth something only if it comes first. A JBM that dies before its start is counted does so
at every start, and nothing gives that watch back. Ahead of the count run only the watchdog's start, the
caches, the kernel's own lists, the log kept in RAM and the retained memory. The regulators, the clocks and
every other driver come after. The `jbm_start_order` test of a watch's build
([start_order.py](../../jbm/tests/start_order.py)) reads the order from the ELF, and fails on anything there
that is not in its short list, each with a reason, and on a watchdog that is not first.

A start that ends right after the count still ends in a reset. A crash resets the watch at once
(`CONFIG_RESET_ON_FATAL_ERROR`). A hang, a crash whose handling hangs and a core that a second fault has locked
up are left to the watchdog, which runs from a clock of its own, 8 s after its start. A crash or a hang
before the watchdog's start is all that remains: the boot loader has stopped it by then.
`CONFIG_JBM_TEST_EARLY_FAULT` and `CONFIG_JBM_TEST_EARLY_SPIN` make a JBM that ends there on purpose, for a
watch too.

Three places write the backup table: the confirmed restore, the way back, and JBM
[for itself](#jbms-update-and-the-partition-tables) ([ftab.h](../../boot/include/boot/ftab.h)). All three read
each of the table's pages back before the next, and the state that makes the boot loader take the table
goes in last, over nothing but a table that read back whole. Where a page fails, the block is erased
again. So whatever a power cut or a write that went wrong leaves, the boot loader goes by a whole backup
or by the table at 0x0, which nothing here writes. That one runs the watch's own firmware, or JBM again if
JBM is in slot A. JBM then finds a backup that does not read and tries again, without trusting it: it goes
back if

- the backup's block holds what a write of the table that was cut can leave there, and nothing else,
- what still reads of the backup does not run one of JBM's own slots,
- the boot record, read raw, has nothing begun, since a takeover that was cut leaves such a backup too,
- its own bytes are in one of the two original slots and not in the other, which is the slot to go to,
- and that slot passes the same checks as ever, and is not the one JBM runs from.

A mistake in finding its own bytes puts JBM in neither slot or in both, and then nothing is written.

The first of these is for a watch JBM does not know, whose vendor may keep something else in that block, a
boot loader for example. To write the table there would destroy it. Whoever writes the table, JBM or the
watch's own update, erases the block and then writes the table's pages and the state's page, and no others.
So the way back reads the whole block first and takes each page by itself, as the order in which the update
writes them is not known:

- A page that does not read, by its ECC, is one torn or gone bad. An erased one is not written yet, or again.
- A page of the table has what the table at 0x0 has there, as the backup is a copy of it. Only what an update
  may change can differ: the image headers of the two slots, which slot runs, and the bytes after the table's
  end, where the watch's own update leaves what was in its buffer. If the first page has the magic and the two
  slots in the places the table at 0x0 has them, it is a table, and its other pages are not compared.
- The state's page begins with the magic, and every page after it is erased.

If any page is something else, the block is not JBM's to write: nothing is, and the log and the menu say that
the backup table's block holds something else. The restore the user confirms takes the same road there, so it
writes nothing either. Only a block of which no page reads cannot be told from a torn table, and is taken for
one. None of this is asked once the boot record has anything begun, nor in the old places: JBM takes over only
watches it knows, and there the block is the table's.

The backup's block may have gone bad and been swapped for a spare one. The boot loader reads the table
there, so the way back does too: it finds the newest table of bad blocks itself, before any driver runs,
and only reads it ([early.h](../../jbm/guard/include/jbm/guard/early.h)).

### The charger of a watch JBM does not know

What JBM sets in the charger is for the HK10's battery: it is charged to 4.35 V, and by a current that goes
with the screen. The charger's part code tells the chip, not the watch it is in nor the battery behind it. So
JBM only reads the charger as it starts (`CONFIG_CHARGER_ETA4662_AS_FOUND`), and sets it up once it knows
that the watch is one of its own ([power.c](../../jbm/start/power.c)), by either of two answers:

- JBM took the watch over for certain (`takeover_certain_raw()` in
  [takeover.h](../../jbm/jobs/include/jbm/jobs/takeover.h)). The slots are in the old places, a table that
  reads is of such a watch, or the backup table reads and runs one of JBM's slots. Where the backup does not
  read, the boot record says that something was begun. This is read from the chip itself, so it holds for a
  flash that is only read too. Whatever does not read is no evidence.
- Or JBM installs on the watch: its flash can be written, and its model is one JBM knows and
  [serves](#the-watches-a-jbm-serves).

Each is asked at a time of its own:

- The takeover before the start's thread runs, so before the screen, and in a silent start too. It takes a few
  pages.
- The model once the screen is up, where the start looks for it anyway, for the menu and the web page. It may
  take much of the watch's own firmware to find: some 6 s on a Max+, and longer on a watch whose two slots are
  both read to their end for nothing. Looked for before the screen, it would leave the watch dark for as long
  at the first starts after JBM was put on it, when it had better not look dead. A start looks for it
  once, and a silent one not at all.

So a watch JBM knows but has not yet taken over is charged as its own firmware left it for those seconds of
each start, and as JBM has it from then on. Meanwhile the screen may have gone dark: the current is set again
after the setup, for the screen as it is by then ([screen_power.h](../../jbm/front/include/jbm/front/screen_power.h)).
A setup that failed after the first answer is tried again after the second, on a model JBM knows.

One start asks sooner: one by a wake-up from power-off with the crown not held, which may turn the watch off
again. That is done on a model JBM knows only, so the model is looked for at once. The charger is set up by
it, and then says whether it is plugged in.

On any other watch JBM writes not one register of the charger, does not touch the pin of its interrupt, and
says so once in the log, with the reason. The menu, the backup, a program in RAM and the restore work as ever,
and so do the battery and whether the charger is plugged in, which are only read. This is what follows for the
battery:

- Charging goes on, or stays off, as the watch's own firmware left it, with that firmware's limits and at one
  current, whether the screen is on or not.
- JBM feeds no watchdog in the charger. If the firmware left the charger's own I2C watchdog running, it runs
  out, and the charger goes back to its power-on values. A battery that ran flat does the same. These values
  have charging off: the watch then runs from its input for as long as that is there, and the battery is not
  charged under JBM.
- The way back sets that right. The watch's own firmware sets its charger up itself at every start.

A program loaded into RAM brings a driver of its own, and what that one does with the charger is up to
[how it was built](../development/ram-image.md#a-watch-nobody-knows).

`CONFIG_JBM_TEST_CHARGER_AS_FOUND` has JBM treat every watch's charger so, for a test on a watch it knows.

### Powering off a watch JBM does not know

Two pins turn a watch on again from power-off, the crown's and the charger's, and JBM has them from the
HK10's board. On another model they may be elsewhere, and a watch powered off there would stay off until its
battery is flat. So JBM powers a watch off only by one of the two answers that have it
[set up the charger](#the-charger-of-a-watch-jbm-does-not-know): it installs on the watch, or has taken it over
for certain.

The start asks this once, with the model it has just looked for ([wake.c](../../jbm/start/wake.c)), and tells
the session, whose view then says whether the watch may be powered off
([view.h](../../jbm/session/include/jbm/session/view.h)). On any other watch:

- The menu has no "Power off", and the restart takes the whole row.
- The web page still has the button. Every way of asking goes through `session_answer()`
  ([view.c](../../jbm/session/view.c)), which refuses there, in the menu and during a job. The session and the
  job go on, the log says why, the page gets an error, and in the menu the watch and the page show "Not powered
  off: this watch might not turn on again."
- A wake-up from power-off that is not to turn the watch on does so all the same
  ([power.c](../../jbm/start/power.c)). This one goes by the model alone.

## Taking the watch over

The table at 0x0 is the one part of the flash that nothing can replace: without it the boot ROM finds no
boot loader, and only a serial line inside the case brings such a watch back. It is therefore never
written, by no program and in no state. The raw NAND driver refuses its block, as it does the boot
loader's (`protected-blocks` in the [layout](../../boards/hk/hk10promax/hk10promax-layout.dtsi)).

That table runs the watch's own slot A, at the same place on every watch JBM takes over, and stays so for
good. JBM's slot A begins at that very place. Whenever the boot loader does not take the backup table, it
goes by the one at 0x0 and starts JBM's slot A.

| Region | Offset | What was there |
| --- | --- | --- |
| `jbm-a`, 2 MB | 0x2c0000 | The start of the watch's own slot A, which the table at 0x0 runs |
| `jbm-b`, 2 MB | 0x4c0000 | The rest of slot A, and the start of slot B |
| `code-a`, 3.75 MB | 0x6c0000 | The rest of slot B, and what follows |
| `code-b`, 3.75 MB | 0xa80000 | What follows slot B |

Slot B begins elsewhere on each watch, but always inside `jbm-b`, and ends inside `code-a`:

| Watch | Slot A, from 0x2c0000 | Slot B |
| --- | --- | --- |
| HK10 Pro Max | 0x389000 bytes | 0x660000 |
| HK10 Pro Max+ | 0x3b9000 bytes | 0x680000 |
| HK10 ULTRA3 | 0x360000 bytes | 0x620000 |

So `jbm-a` has nothing of slot B on any of them, and a JBM has to fit the smallest of these slots, the
ULTRA3's. From `boot-record` at 0xe40000 on, the layout goes by itself.

JBM came into slot A or slot B by the watch's own update. The takeover makes the watch JBM's in these
steps, and a cut in any of them leaves a watch that starts a whole JBM, which goes on from there:

| Step | Power lost during it |
| --- | --- |
| 1. Everything is checked, and nothing written: the model, the charger, that the running program is what its slot holds, that the table at 0x0 runs slot A at `jbm-a`, plain, at least as long as `jbm-a` | Nothing has changed |
| 2. The boot record says that the takeover has begun. From here on the watch's own firmware is not gone back to | The backup table still starts JBM from the slot it came into |
| 3. The device info is written | As before |
| 4. If JBM came into slot B: it is copied to `jbm-a` and read back. In slot A it is there already. The boot record says what `jbm-a` holds | As before. Slot B is not touched until step 5 is over |
| 5. The backup table is written with JBM's slots, running `jbm-a` | The backup is the old one, the new one, or none: slot B, or `jbm-a` by either table. All three hold this JBM |

Only then does anything go over slot B. A watch counts as taken over from the moment the backup table
reads and runs one of JBM's slots. The table at 0x0 says nothing about it, as it is the same before and after.
Where the backup does not read, the boot record tells a watch JBM has begun on from one it has not.

The watch's own firmware has used the flash where JBM and JanusOS put theirs, the boot record's blocks too. So
the record's first block is erased before its first record goes in, also if it looks erased: a cut in that
erase leaves a block whose first page is, and pages after it are not. Such a block is an empty record.

A watch whose table at 0x0 does not run slot A at `jbm-a` is one JBM does not know. It is only backed up, and
JBM installs nothing on it. One kind of watch has another `jbm-a`:

### A watch from before 0.0.1

A JBM from before 0.0.1 had its slots after JanusOS's, and its takeover wrote the table at 0x0, to run its
slot A there. Nothing writes that table again, so the slots of such a watch stay in their old places for good:

| Region | Offset there |
| --- | --- |
| `code-a`, 3.75 MB | 0x2c0000 |
| `code-b`, 3.75 MB | 0x680000 |
| `jbm-a`, 2 MB | 0xa40000 |
| `jbm-b`, 2 MB | 0xc40000 |

Each start of JBM chooses the places once, before it looks for a slot
([layout.h](../../boot/include/boot/layout.h)), and one program serves both kinds of watch:

- They are the old ones if the table at 0x0 runs slot A at 0xa40000, 2 MB long, plain, with an image at least
  as long. They are the devicetree's for any other table, and that table then has to be one JBM knows.
- The table at 0x0 is the only judge as long as it reads. If it does not, the backup says it: one that runs a
  slot of 2 MB at 0xa40000 or 0xc40000 is of the old places, as no other table has a slot there. JanusOS still
  starts from its slot then, but nothing is installed, and the way back from a JBM that hangs writes nothing.
- If neither reads, the places are not known. JBM writes no slot and no table, passes the boot record over and
  shows its menu.

In the old places JBM has taken the watch over for sure, as none but JBM ever ran there. So a backup that does
not read, or runs none of JBM's slots, is only written again there, even if the boot record is empty. JBM then
tells its slot by its own bytes. There is no takeover and no way back to the watch's own firmware. Everything
said below holds in both places.

That JBM could also leave a table at 0x0 that runs its slot B. JBM does not know such a watch.

## Who may connect

A client may use JBM once the watch's user has allowed it by comparing a number
([session](link-session.md)), or if it comes with a key from before a restart. The question
goes over any screen ([view.c](../../jbm/session/view.c)), lights it, and shows the number and the
seconds that are left. When it is over, whatever the answer, the screen from before is back.

- **Only the watch answers.** The web page has buttons for JBM's other screens. The two answers to this
  question are not among those it may give ([remote.c](../../jbm/front/remote.c)).
- **Both keys held for a second allow.** A JBM opened by its keys may have a screen that shows nothing
  or takes no touch. Both have to be let go once the question is there, as they are also held to open the
  menu. The motor says that it was taken. The screen mentions the keys once nobody has answered for
  some seconds ([keys.c](../../jbm/start/keys.c)).
- **Being connected proves nothing.** A start of JBM counts as one that failed until a client is trusted
  ([fallback.h](../../jbm/start/include/jbm/start/fallback.h)). Without one after
  `CONFIG_JBM_PAGE_WAIT_S` the watch restarts, and after a few such starts its own firmware is back, but
  not where [JBM stays](#back-to-the-watchs-own-firmware). A question that is open at that moment is let
  end first. So a stranger nearby cannot keep a watch in JBM by connecting to it. A web page from before
  the session cannot do so either.

An installation can start while the waiting screen consumes a request
to return to the menu. In that case the receiver inherits the stop
request and exits at its next safe point. The sender's subsequent abort
completes the cancellation. A retry can reuse the prepared slot.

## A program in RAM

Every JBM takes a program from its menu into RAM and starts it there
([ram.h](../../jbm/jobs/include/jbm/jobs/ram.h)): a JanusOS made to run like that, another JBM, or the first
program for a watch nobody knows yet. It is for developers, and each release of either program has
[a package](../development/release.md#which-file-for-which-watch) for it. JBM writes nothing to the flash
for it and records nothing. So it asks for no charger, no battery and no model it knows, and it takes one with
a flash that is only read, or does not read at all. JBM's count of starts is cleared as the program leaves. A
restart ends the program, and the watch starts what its flash holds.

That gives nobody more power over a watch than they had:

- Only a client that the watch's user has [allowed](#who-may-connect) can send one, as with everything else
  JBM does.
- Such a client can install a program as well, and that one stays.

The program itself can do what an installed one can, and that includes writing the flash. On a watch JBM
installs nothing on, this is the one way to run another program, and there too the user has allowed the client.

A program is taken only while the menu shows. One that is linked to run neither at the top nor at the bottom of
the PSRAM is refused as its first bytes come in. The watchdog runs on, so one that hangs is ended by it.

## JBM's update and the partition tables

JBM has two slots. An update goes into the one not running and starts on
trial. The JBM that runs starts it, by a handoff that any reset forgets, and no
table is touched. So a new JBM that dies at once is over with the next reset:
the boot loader starts the old one, which gives it up. Once the new JBM is up
it is confirmed, and the backup partition table is switched to it
([self.h](../../jbm/jobs/include/jbm/jobs/self.h)).

A JBM's package does not say which watch it is for. The web page knows, and sends the one for the model
JBM tells it. Should a JBM for [another kind of watch](#the-watches-a-jbm-serves) come in all the same, it
would be up and confirmed with a dark screen, and take no other. So on trial it looks for the model first. On a
watch it knows by its name and does not serve it confirms nothing and restarts the watch, and the JBM before gives
it up.

The table at 0x0 runs slot A at all times. While the backup is written, or if it
is ever lost, that is the JBM the watch starts. On a watch taken over the backup
is therefore never written while slot A holds no whole JBM, as the boot record
has it and its bytes read back
([slots.h](../../jbm/guard/include/jbm/guard/slots.h)). Slot B's JBM copies
itself there first, and records it. An update into slot A that was cut leaves
such a slot A while the backup runs slot B. Slot B's JBM puts that right at its
next start once it is up, in the same way: not on trial, not one loaded into RAM,
and before it lets a new update in. A cut during that changes nothing for the
boot loader, and the start after begins again.

The vendor's boot loader goes by the backup table if its two magic numbers are
right and does not look at the ECC. JBM takes a page whose ECC fails for
unreadable. After a cut in the last page of the backup the two can differ: the
watch runs slot B while the only table that reads names A. JBM therefore tells
its slot by its own bytes ([own.h](../../jbm/guard/include/jbm/guard/own.h)).
Its next start writes the backup again
([takeover.h](../../jbm/jobs/include/jbm/jobs/takeover.h)), after slot A if that
needs it. Until the backup reads no update of JBM is taken, because it could go
over the slot that runs.
The way back from a JBM that hangs
([early_back.c](../../jbm/start/early_back.c)) tells its slot in the same way, but it writes the backup
there and then, also on a watch that is [not taken over](#back-to-the-watchs-own-firmware).
It goes to no slot but one that is whole. It cannot copy: from a JBM in slot B that hangs over a slot A
that is not whole there is no way back, and nothing is written.

JBM tells the JanusOS it starts nothing of itself. JanusOS reads the version of the JBM beside it from the
flash ([jbm.h](../../boot/include/boot/jbm.h)): the table in effect says which slot runs, the table at 0x0 says
[where the slots are](#a-watch-from-before-001), and the program there has its version in its own bytes. There
is no version if that slot is empty, if a page of it does not read, or if its program says none. The version
of the other slot is never taken for it. There is none either if the backup does not read, because nobody can
tell then which table the boot loader took. The next start of JBM writes that backup again.

## QEMU coverage

The [JBM bridge tests](../../jbm/tests/mps2.cmake) seed emulated NAND
with synthetic vendor tables and compare both copies after model checks.
For a [program in RAM](#a-program-in-ram) JBM has one code slot's size in emulated memory.
After a cancellation or disconnect the receiver can be released before
the menu is published. Wait for publication before querying the screen
or retrying a transfer. The bridge checks both events in order.
A completed handoff exits through semihosting with status 77 for JanusOS
or 78 for JBM.

The [boot chain](../../jbm/tests/boot_chain.py) runs JBM start after start on
one flash file. It plays the boot loader's choice of table and the
trampoline's handoff on the host. The retained boot counter and the handoff
are a host file, the simulator's retained memory, which a reset keeps and a
power cut loses. The tests cover JBM's update into either slot, its trial
and confirmation, the switch of the backup table, the way back from a JBM
that hangs on trial or later, a power cut at every write of these, and a
backup table torn where the boot loader still goes by it. After each cut an
update still has to go in, and the way back from it to work. After every start
of every test the block of the table at 0x0 has to be what it was.

The takeover's tests, `take_*`, start from both slots of each watch JBM knows. `take_cut_*` ends the power in
each of its writes and erases, `take_again_*` ends it in each write of the backup table and then in each
write of the next start, and `take_reset_*` resets the board there, which keeps what a power cut does not.
Where such a cut may leave the boot loader going by either table, both are gone on from. `take_bad_*`
has the table's block go bad as it is erased and in each of its writes. After each the boot loader has to
start a whole JBM, the takeover to end, JBM's update to go in, the way back from it to work, and JanusOS to
be installed and to start. `take_hangs_*` has the JBM of a takeover that was cut hang: from its first
word in the boot record on the way back writes nothing. `take_wrong_*`, `self_wrong` and `given_back_wrong*`
have a byte of each page of the backup table go in wrong without a word from the chip, through each of its
writers: the state must not follow, and a whole program start. `table_lost_*` erases and tears the backup of a
watch taken over, and `mend*` cut an update into slot A and what puts it right.

All tests of a watch taken over run three times: as `jbm_chain_old_a_*` and `jbm_chain_old_b_*` too, on a watch
with the [old places](#a-watch-from-before-001) whose backup runs slot A or slot B. `old_kept` erases and tears
the backup there and has it run a slot that is not JBM's, with the boot record kept and emptied. `main_lost` has
the table at 0x0 not read, with and without the backup, on both kinds of watch: an install of JanusOS and an
update of JBM are refused, and no byte changes but in the slot and the record of a JBM that is put right. A
JBM that hangs is not gone back from then, as the backup alone is not enough for it.
`old_unknown` is the watch whose table at 0x0 runs slot B.

`janus_cut` installs JanusOS over the older of two on each of these watches, and ends the power or resets the
board in each write and erase of it. No JBM slot and no table may change. JanusOS then starts from the other slot
as long as `/sys` is still what came with it. Once `/sys` is erased JBM's menu comes up instead, until the next
install ends: that one has to go in and start after every cut.

The chain also starts from watches JBM was just put on, in either slot, by their own firmware, which has left
something in the blocks of the boot record and the device info: no watch's flash is an erased one. The
simulated NAND [plays a chip](storage.md#flash-chips-the-driver-does-not-know) the driver does not know.
`given_back` confirms the restore, `no_page` lets three starts wait for a page that does not come, and in
both the watch's own firmware has to be what the boot loader starts, with the backup table's block alone
changed. `given_back_cut` ends the power in each write of that, and again in each write of the second try.
`torn_vendor` does the same from a backup that the watch's own update left torn, and has each condition of
going on from it fail. `torn_pages` goes back from all that a write of the table can leave, its pages written
in either order, and `not_a_table` from no block that holds something else, which has to stay as it is to the
byte. `not_back` has what is refused, with the reason the web page reads, `no_table` a chip
JBM makes no table on, `strange` the restore of a layout nobody knows, and `not_offered` the menus without a
restore, a watch taken over whose boot record is empty among them. `ram` loads a program into RAM on each
kind of watch, and holds that nothing is written and no start counted. `trial_unserving` sends an update
that is a JBM for another kind of watch, and `unserving` and `stay_wait_unserving` put such a JBM on a
watch. `off` asks to power off each kind of
watch, and holds that it is done on those of a model JBM knows or taken over, and refused on the others.

The `stay_` tests are of a watch JBM installs nothing on, once for its model and once for its flash, where
a client was allowed. A start with nobody there waits past several `CONFIG_JBM_PAGE_WAIT_S`, and three that
end in a reset give the watch back. A client between them, ten restarts from the menu in a row, with powering
off refused before every other one, and five programs from RAM that reset the watch leave JBM there. A power
cut and the confirmed restore end it. `stay_not` puts the bit on watches it is not for. `early_fault` and
`early_spin` put a JBM on that ends as soon as its start is counted, and the fourth start gives the watch back.

The programs run from their ELF files, not from the slots, so the host tells
a simulated JBM which slot it was started from. Comparing the running program
with its slot and the SRAM trampoline require the watch.

`jbm_q_rest` leaves the menu alone until the screen goes dark and lights it
through the web page. `jbm_q_client` has a client that nobody has allowed, for which JBM must go on
waiting, and the question refused, given up, not answered and allowed. The web page's own answer must
be refused. `jbm_q_client_keys` answers by the two keys: one alone, both for too short a time, and both held
since before the question must do nothing. The simulated link plays the client's part. The session
itself is tested in JanusOS, which has a radio in QEMU. The loaded handoff and the panel itself require the watch.

See [Storage](storage.md) for first-confirmation effects and
[Firmware updates](firmware-update.md) for transfers.
