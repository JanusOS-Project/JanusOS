# What the connected phone can do

Some of what the watch offers is done by the phone. This document says how the watch
knows whether the phone at hand can do it, and what the user sees while it cannot. It
builds on the [companion link](companion.md) and on
[launcher destinations](system-surfaces.md).

## Problem

A watch meets phones with an older app, with another companion or with none, and the
phone goes away and comes back. An app or a page must not work that out for itself: it
would compare versions, ask the link, and say it in words of its own.

One mechanism answers "can the phone do this now". A page binds a topic. A destination
names what it needs, and the system keeps it waiting and tells the user why.

## What decides

Each side lists its services in [Hello](companion-protocol.md#hello), with a version
and feature bits for each. That list decides, and nothing else. The app's version, the
firmware's and the minor version of the protocol are for people to read: an update of
the app may have changed its looks only, and another app has versions of its own.

A **feature** is something the watch can have the phone do, whatever protocol the phone
speaks. The protocol's document has the
[table of features](companion-protocol.md#features) with the service, the lowest version
of it and the feature bits that each one takes.

| Feature | The watch can |
| --- | --- |
| `ring` | Have the phone ring, for Ring Phone in Settings and the [control center](control-center.md#the-control-center) |
| `media` | Control [what the phone plays](now-playing.md) and ask for its cover |

The time and the language are no features. The phone sets them of its own accord and
the watch never asks, so there is nothing that could be missing.

## From Hello to the topic

```mermaid
flowchart LR
    H["Hello: services"] --> C["janus/core.c: the table"]
    C -->|set of features| P["host: the session's phone"]
    P --> A["host_ask(): the gate"]
    P --> F["feature/phone.c"]
    L["link: bonds"] --> F
    F --> T[("phone/features")]
    T --> X["Pages, by When"]
    T --> N["wm/need: destinations with .needs"]
```

1. [`companion/janus/core.c`](../../companion/janus/core.c) has one table from feature to
   service, version and bits. A feature is there if one entry of the phone's list has the
   service, at least that version and all of the bits. An entry without a version says
   nothing. Another protocol fills the same set its own way.
2. The host keeps the set with the session. `host_ask()` is the only way to ask a phone for
   something. Each question belongs to a feature, and a question whose feature the phone does
   not have is refused with `-ENOTSUP` and never sent.
3. [`companion/feature/phone.c`](../../companion/feature/phone.c) publishes `phone/features`.

A new question without a feature does not compile, and a feature without a row in the
protocol's table does not either.

## The topic

`phone/features` is a state with one `DC_U8` field for each feature, named after it:

| Value | Name in `datacenter/topics/phone.h` | Meaning |
| --- | --- | --- |
| 0 | `DC_FEATURE_UNKNOWN` | No link to a phone in this build, it failed to start, or it has not read yet which phones it knows |
| 1 | `DC_FEATURE_UNPAIRED` | No phone is known |
| 2 | `DC_FEATURE_AWAY` | A phone is known and has no session |
| 3 | `DC_FEATURE_MISSING` | A phone is connected and does not list it. A newer app may |
| 4 | `DC_FEATURE_READY` | The phone does it now |
| 5 | `DC_FEATURE_NEVER` | A phone is connected, does not list it, and no app for it ever will |

3 and 5 are apart because the user can do something about the first one only. 5 comes from
a table of platforms per feature in `companion/feature/phone.c`: a computer has no ringer.
The table has none for `media`, as each of them can play something. 5 is also what a protocol
gets that has no way to ask a phone for anything. The table says what to tell the user and
never takes something away: a listed service always wins. A platform goes into it when it is
certain, so one that is not known is not in it.

With several sessions the best answer counts: ready if any of them has it.

The `DC_BOOL` field `update` is 1 while any feature is 3. Settings > Phone tells it.

`phone/link` says who is there, and no longer what they can do.

## A page

A page that offers a single action of a phone binds the feature's field with
[`When`](ui-format.md), and hides or dims the action for each value but 4. A
page does nothing else about it. It does not look at `phone/link` for this.

Settings > Phone shows Ring Phone while `ring` is 4. Under "Connected" it has one quiet
line while `update` is 1, "Update Janus on your phone". It has none for a feature the
phone can never have.

## A destination

An application or a system surface that makes no sense without a feature says so in
its descriptor and does nothing else for it:

```c
struct apps_desc {
	/* ... */
	/** What it needs of the connected phone: a feature, a field of "phone/features" */
	const char *needs;
};
```

`apps_validate()` refuses a name that is no feature, so the firmware does not start
with one. It also wants `APP_NO_ROOT`: a page of the strip is in sight without being
opened, and there is nobody to hold it.

A page of the catalog that binds another `phone/` topic than `phone/link` and
`phone/features` belongs to a destination with `needs`. A test goes through the catalog
for it.

### While it has to wait

The destination is opened as ever: its icon, its picture growing out of the launcher, its
title, its box, the crown press that leads back. Only what is in the box is the
system's, [`S:system/need.xml`](../../assets/system/need.xml): the title of the
destination, the clock, a picture and one line.

| `phone/features` | English | Chinese |
| --- | --- | --- |
| 1 | Open Janus on your phone to pair | 在手机上打开 Janus 来配对 |
| 2 | Your phone is not nearby | 手机不在附近 |
| 3 | Update Janus on your phone | 请更新手机上的 Janus |
| 5 | Not available with this phone | 这部手机不支持 |

For 0 there is only the title at first. It lasts a second or two after a start, until the
link has read its bonds. If it is still 0 after 10 s, the line is the one of
Settings > Phone: this watch can't connect to a phone yet.

No code of the destination runs meanwhile: no thread is made, no `enter` called, no page
of its own built. The app manager has the state `AM_HELD` for it: in front, and not running.
So the destination is still the one in front for everybody who asks, and does not count as
ended.

### When the phone is ready

```mermaid
stateDiagram-v2
    [*] --> Held: opened, not ready
    [*] --> Runs: opened, ready
    Held --> Runs: ready
    Runs --> Held: gone for 10 s, or for good
    Held --> [*]: crown press
    Runs --> [*]: crown press
```

The other content is built in steps, beside the one that is shown and out of sight, while
the GUI has nothing else to do. Then it takes its place in one frame:

- To run: the application is started or resumed, or the surface entered, and then its page is
  shown. This is the order of every launch.
- To wait: the application is suspended or the surface left, the pages open over its own are
  closed, and then the line is shown. This is the order of every return.

The box stays, and with it everything that refers to the destination. The exchange waits
until nothing moves, no finger is on the glass, all texts of the new content are there and
the launcher takes no picture of the old one.

A panel over the destination, such as the one for pairing, is above the box and has no part
in this. It can come at any time, and the content under it changes when it is due.

### A phone that is gone for a moment

Phones lose the connection for some seconds and come back. A destination that runs goes on
for 10 s after its feature went from 4 to 2 or 0, and nothing on the screen changes. The
other values are certain, and it waits at once: the phone was unpaired, or is connected
and does not offer it.

The 10 s are only for one that runs. Opening one goes by the value at that moment. Rows
and buttons of other pages go by the topic, without the 10 s: a tap would fail.

An application in the background goes on running there. It is held when it is in front.
What it does without its phone in the meantime is its own business.

### In the dark

A dark screen builds nothing and exchanges nothing. The topic is followed, so the 10 s pass
in the dark too. When the screen lights, the destination is there as it was left. What is
due follows in the first turns with nothing else to do.

### What can go wrong

| Case | What happens |
| --- | --- |
| The feature comes or goes while the page is being prepared in the launcher | The launch ends as it was begun, except that nothing is started that would have to wait. The exchange follows at rest |
| It changes back while the other content is being built | That one is dropped |
| `need.xml` or the destination's page does not load, no memory for the application, `enter` refuses | The destination goes back to the launcher, as one that has ended does |
| Memory is short | One that is held in front is not ended to make room, as any other in front |
| The language changes | Texts follow at once, fonts with the next content, as for any launched page |

## Add a feature

1. A row in the [protocol's table](companion-protocol.md#features), and examples in
   [`companion/vectors/`](../../companion/vectors/).
2. `enum companion_feature`, and the row in `companion/janus/core.c`. The compiler asks for
   the rest: the field of `phone/features` in `companion/feature/phone.c`, and the platforms
   that never have it.
3. The question itself in `enum companion_ask`, with its feature.
4. `.needs` in the descriptor of the destination, or `When` in the page.

There is no field for a feature before the watch has a use for it.

## Alternatives not taken

- **Compare versions.** It needs a list of which version had what, for every app there is, and
  it is wrong for a version whose service was turned off.
- **A page of its own for the line.** Opening it instead of the destination takes the title,
  the launcher's picture and the way back along with it, and a phone that connects would have
  to start another launch.
- **A panel over the destination.** It takes the modal slot, and the panel for pairing could not
  come up, which is what the user is asked to do. The destination would run unseen under it.
- **Each destination draws its own line.** Every one would have to do all of the above, in user
  mode without access to the topic.

## Verification

| What | Where |
| --- | --- |
| Hello and the features that follow, the released apps' among them | `companion/vectors/`, run by `tests/companion/` and the app |
| Each value of the topic, several sessions, a question that is refused without a word to the phone, a feature for every question | `tests/companion/` |
| Names in descriptors, pages that bind a phone's topic | `tests/wm/` |
| A surface and an application with `needs`: each line, no start before the phone is ready, the exchange both ways, a short and a long loss, the dark, a panel above, the language, each way back, memory | `tests/wm/` |
| Settings > Phone in every state, phones that list what the released apps do and one that lists nothing | `tests/scripts/`, in QEMU |
