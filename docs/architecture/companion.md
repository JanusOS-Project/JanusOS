# Companion link

How JanusOS talks to a phone. The wire format of our own protocol is specified in
the [Janus Companion Protocol](companion-protocol.md). This document is about the
code: which part owns what, and where another protocol plugs in.

Status: the layers and our own protocol are implemented. The adapter for
Gadgetbridge is designed for and not written.

## Problem

The watch will speak more than one protocol. Our app speaks ours. Gadgetbridge, a
free Android app for many watches, speaks another one, and so would a phone's
operating system with its own notification service. They differ in everything
visible on the wire: the GATT service, framing, encoding, who asks whom. They
agree in what they are for: set the time, copy the steps, show a message.

So the code that knows *what a phone may do to the watch* must not know *how a phone
says it*. The [data center](datacenter.md) already has the topics for most of it,
but a protocol needs more than topics: a history to page through, one request in
several steps, an answer in the unit the feature has and not in that of a schema.

## Layers

```mermaid
flowchart TB
    subgraph watch [System]
        DC[Data center topics and services]
    end
    subgraph companion [companion/]
        F["Features: time, activity, settings, device, find, media"]
        H["Host: sessions, one thread, which protocol"]
        J["janus/: our protocol"]
        G["gadgetbridge/: later"]
    end
    subgraph link [link/]
        E["Endpoints: one GATT service each"]
        R["Radio: advertising, connection, pairing, power"]
    end
    F <--> DC
    J --> F
    G -.-> F
    H --> J
    H -.-> G
    E --> H
    R --- E
```

| Part | Owns | Must not know |
| --- | --- | --- |
| [`link/`](../../link/) | Bluetooth: advertising, the one connection, its parameters and power, pairing and bonds, the GATT services | What the bytes of a companion mean |
| [`companion/host/`](../../companion/host/) | The companion's thread and executor, the session of each connection, its queue and its end | Any protocol's format |
| [`companion/feature/`](../../companion/feature/) | What a phone may ask for and hear of, in plain C structures. The checks that every protocol needs | Bytes, schemas, Bluetooth |
| [`companion/janus/`](../../companion/janus/) | Packets, messages, the session and the translation between schemas and features | Topics and services. It reaches the watch through features only |
| [`companion/start/`](../../companion/start/) | Which protocol speaks on which endpoint in this build | Everything else |
| Services | The state itself. They work without a phone | That there is a phone, except for the `phone/` topics |

The dependency rule in one line: `janus` → `feature` → data center, `link` is
joined to the host at start, and nothing points back. The build keeps it. Each part
is a library of its own, and what a protocol may include is in
[`companion/include/`](../../companion/include/companion/), which shows neither the
data center nor the link. nanopb and the generated headers are visible to
`companion/janus/` alone.

## Transport

A protocol gets whole packets and sends whole packets.
[`link/endpoint.h`](../../link/include/link/endpoint.h) is the contract. The
Bluetooth endpoint implements it in the firmware, the tests implement it in memory:

```c
struct link_endpoint_ops {
	/* A peer subscribed. packet is the longest one either way. From here on it may be sent to */
	void (*opened)(uint32_t peer, uint16_t packet, void *user);
	/* The longest packet has changed, for those sent from now on */
	void (*resized)(uint32_t peer, uint16_t packet, void *user);
	/* One packet, valid during the call. False if there was no room: the link then closes */
	bool (*input)(uint32_t peer, const void *packet, size_t len, void *user);
	/* Gone, for whatever reason. No call for this peer follows */
	void (*closed)(uint32_t peer, void *user);
	/* The link is about to end the connection. Say the last words, then link_endpoint_close() */
	void (*leaving)(uint32_t peer, enum link_leaving why, void *user);
	/* What link_known() gives from now on: once the bonds are loaded, and at each change */
	void (*known)(bool known, void *user);
};

/* Whether a phone has a bond, connected or not */
bool link_known(void);
```

The callbacks run on the link's threads and Bluetooth's, one at a time. They copy
and return. Sending may wait for a free radio buffer and therefore belongs on the
companion's own thread. `peer` names one session for good: a phone that
unsubscribes and subscribes again on the same connection is a new one. A late call
for an old one does nothing.

`leaving` is for the last words. It comes with `LINK_FORGOTTEN` when the watch's
user forgets every phone, and with `LINK_STOPPING` before a restart. The host has
the protocol say why before anything else that waits, then closes. The connection
ends once the packets sent before `link_endpoint_close()` are out, or after 1 s.
`closed` follows in either case. An owner that has nothing to say leaves the member
`NULL`.

`link_endpoint_forget()` is for a phone that asks to be forgotten itself. The owner
sends its last words and calls it in place of `link_endpoint_close()`. It deletes the
bond of that phone alone. `leaving` is not called, as the owner knows. An app may
disconnect as soon as it has its answer, so the last peer can be forgotten even after
its `closed`. A number older than that does nothing.

`link_endpoint_key()` gives a peer the [key](link-session.md#an-app-of-a-paired-phone) of the
serial service, with which its phone may write firmware. It goes this way and not through
the data center, where anything on the watch could ask for one: only a session on this
endpoint can, and it exists on an encrypted link with a paired phone alone.

`known` and `link_known()` tell whether there is a bond at all. The bonds are loaded as
the link comes up, before anybody can connect. Until then `link_known()` says no.
`known` comes once they are, with either answer, so that an owner can tell a watch
without a phone from one that is still starting. An owner that starts later gets it
from `link_endpoint_start()`. Afterwards it comes when the first phone is paired with
and when the last one is forgotten, with or without a session.

An endpoint is a GATT service with its own idea of who may use it. The web
page's serial service and the companion's are two endpoints on one connection.
The radio does not care which one a client uses, only that it uses one: a
client that subscribes to none within 20 s is let go.

## The link

| File | Has |
| --- | --- |
| [`link_bt.c`](../../link/link_bt.c) | The radio: advertising, connection parameters, the thread, permission to sleep. And the web page's serial service, which JBM has as well |
| [`peer.c`](../../link/peer.c) | The one connection: its generation, who listens on it, whether it may sleep |
| [`phy.c`](../../link/phy.c) | The 2M PHY, asked for until the connection has it |
| [`companion.c`](../../link/companion.c) | The companion's GATT service as `link_companion` |
| [`pairing.c`](../../link/pairing.c) | Pairing, the order of the bonds, forgetting them |

The last two are only built with `CONFIG_JANUS_COMPANION`. JBM and a JanusOS
without it have the link they had: the same services, handles, scan response and
timing.

The serial service and the companion share everything that belongs to the
connection. Each listener has a bit in `peer.c`. The 20 s, the wait for traffic
before the slow parameters and the permission to sleep look at all of them. A
packet either way keeps a fast connection fast for 2 s. On a slow connection only a
packet *from* the phone asks for the fast one: a single event for the phone, such as
new steps, goes out at the slow interval and does not wake the radio up.

The watch asks for the 2M PHY as a connection comes up, and a central that has another
procedure under way then refuses it, which leaves the connection at half its speed.
Therefore it asks up to three times more, 0.3, 1 and 3 s after each refusal or 2 s without
an answer, and the log says what was agreed.

Both services have their own descriptor for notifications instead of the host's.
The host stores what a bonded phone has subscribed to and restores it with the next
encryption. A session would then begin that no phone has asked for, and a phone
whose browser once showed the web page would always look like that page.

The watch's boot manager has no bonds, and a phone would take it for a watch that has
lost its own. Therefore it answers at [another address](link-session.md#three-addresses)
as soon as a phone may be paired with the watch. A JanusOS that runs
[from RAM](../development/ram-image.md) has neither the bonds nor the watch's address: each
start of it is a new device, to be paired anew.

Android keeps the table of attributes of a device it is bonded with, and phones and
browsers remember handles. Therefore the companion's service comes after the serial one,
whose handles are the same in both programs. A change of the table needs GATT caching and
the "service changed" indication, or a new pairing.

A session begins with the subscription, on a connection with security level 4. A
packet that finds no session is refused (`0xfd`). A subscription is refused (`0xfe`)
while packets of the one before are on their way, and before the companion has started:
nobody could take the first packet. A phone that knows the watch is back within
50 ms of the first advertisement, so the companion starts before the link does. A
packet that the owner has no room for ends the connection.

A connection can end while one of our threads is in a call of Zephyr's host. The
host was not made for that: sending used a channel that was gone, which ended in a
fault, and ending a connection that was over already kept its object for good, so that
the watch never advertised again. A [patch](../../zephyr/patches.yml) repairs both, the
second in every build. The first is an option (`CONFIG_BT_CONN_PREEMPTIBLE_CALLERS`),
and the companion selects it. The web page's link without the companion, JBM's too, sends
through the same code without it: its transfer was tuned on a watch, and should be measured
again with it.

## Protocols

A protocol is a table of functions
([`companion/protocol.h`](../../companion/include/companion/protocol.h)), and
`companion_start()` joins it to the endpoint it speaks on:

```c
struct companion_protocol {
	const char *name;
	/* Memory of a session, from the host. Zeroed before opened() */
	size_t session_size;
	/* Longest packets the host has to keep while the protocol is at another */
	unsigned int queue_packets;
	int (*opened)(struct companion_session *s);
	/* One packet, in order. An error ends the session */
	int (*input)(struct companion_session *s, const uint8_t *packet, size_t len);
	/* Some of what companion_session_watch() asked for has changed: which, as bits */
	void (*changed)(struct companion_session *s, unsigned int what);
	/* A time set with companion_session_wake() is over */
	void (*wake)(struct companion_session *s);
	/* Ask the phone for something. NULL if the protocol has no such thing */
	int (*ask)(struct companion_session *s, const struct companion_request *request,
		   uint32_t token);
	/* The watch ends the session: a last word. NULL if the protocol has none */
	void (*ending)(struct companion_session *s, enum companion_end why);
	void (*closed)(struct companion_session *s);
};
```

Every function runs on the companion's thread, so a protocol needs no lock. It
answers what it can at once. For something that takes time it starts a feature's
operation, whose reply comes on the same thread, or never if the session has ended.

`changed` says that something is new and not what it is. The protocol reads the value
from the feature when it sends it, so an event that waited for its time or for credit
has the latest one. The host subscribes to the topics behind it only while a protocol
watches them.

Another protocol is therefore: one directory with its table, one endpoint in
`link/`, one line in `companion/start/`, one Kconfig option. Features, services and
user interface stay as they are.

### Ask the phone

What a protocol has the phone do goes through one function of the host, `host_ask()`. It
finds the question's [feature](phone-features.md), refuses with `-ENOTSUP` what the phone
did not list, keeps the question under a token and has the protocol send it. The
protocol says how it went with `companion_session_answered()`, after 10 s at the latest,
and the host answers for it when the session ends. So a question that was taken has
exactly one answer, which never comes from inside `host_ask()`.

| Question | Has the phone |
| --- | --- |
| `COMPANION_RING` | Ring, or stop |
| `COMPANION_MEDIA` | Play, pause, go to another track, set its volume |
| `COMPANION_FOLLOW` | Tell more of what it plays, or no longer |
| `COMPANION_COVER` | Give a piece of a cover, straight into the memory that the feature has for it |

At most `COMPANION_REQUESTS_MAX` questions wait, which is room for all that the features can
have under way together. More get `-EBUSY`. How many the phone takes at a time is the protocol's to keep.
Ours asks for the pieces of a cover on the slower channel, and when the phone takes only one
more, a question of the user's goes before a piece.

## Features

A feature is what the watch offers a phone, said once for all protocols. Its
functions take and give plain structures with units in their names, check every
value, and end in a data center command, state or query.

| Feature | Offers | Topics |
| --- | --- | --- |
| Device | Identity, battery, draw attention | `system/device`, [`system/boot_manager`](device-info.md#systemboot_manager), `power/battery`, `phone/locate` |
| Time | Set clock and zone together, to the full second, if the user leaves it to the phone | `time/set`, `time/clock`, `time/zone`, `settings/time`, `settings/time_set` |
| Activity | Today, the histories of the steps and the heart rate from a moment on, the resting rates, the daily goal | `health/steps`, `health/hr`, `health/hr_day`, `health/history`, `health/hr_history`, `settings/health` |
| Settings | Read all, change some, hear of changes; [the phone's own language](#whose-language-the-watch-speaks), if the user leaves it to the phone | `settings/*` |
| Phone | Who is connected, [what they can do](phone-features.md), ring the phone | `phone/link`, `phone/features`, `phone/find` |
| Media | What the phone plays with its cover, commands to it ([Now Playing](now-playing.md)) | `phone/music`, `phone/cover`, `phone/cover_read`, `phone/music_ctl`, `phone/music_follow` |

The limits of a protocol stay in the protocol: how many buckets fit a message is
no business of the activity feature, which hands out one bucket at a time.

A feature includes data center topics and nothing of a service. What the topics did not
have for it became one: `health/history`, `health/hr_history` and `time/zone` are queries,
whose answer goes straight into the asker's memory. Whether there is a heart rate sensor is
known from `health/hr_measure` having a value: without one the feature has neither its history
nor its setting. The only thing a feature takes from elsewhere is
the list of languages, `lang/index.txt`, which the language page reads too.

### Set the time

The data center sets whole seconds. The feature sets the zone first, waits for the
phone's next full second, at most 1 s, and sets the clock then. The zone is first
because steps counted before the clock was ever set get their local day from it.

`time/zone` says whether the watch knows a zone. If it does not, or knows it with
another offset for that moment than the phone's, the feature sets a fixed offset, whose
name is `UTC+hh:mm` or `UTC-hh:mm`. The time service understands those. The phone's
user sees the phone's offset, so a watch with an older zone table must not show
another hour.

The phone sets the time while `settings/time.automatic` is 1, as it is by default.
The user can turn it off [on the watch](system-surfaces.md#who-sets-the-clock) or in the
app. The feature then answers `-EPERM`, before it does anything. It asks again after the
wait for the second. If the switch went off meanwhile the clock is left alone, and the
zone is what it was before, unless somebody has set another one since.

The correction reported is what the watch shows afterwards less what it would have
shown by then if nobody had set it. Both are read from `time/clock`, so it has what the
RTC and its driver made of the setting, and not what was asked for.

### Whose language the watch speaks

The watch speaks the phone's language while `settings/locale.automatic` is 1, as it is
by default. The user can choose another one [on the watch](system-surfaces.md#language-selection)
or in the app, and that turns `automatic` off. The phone's own language and what its user
has chosen in the app come the same way, as a change of settings. A language without
`automatic` beside it is the phone's own. While the user has chosen one, the feature
answers it with `-EPERM` and changes nothing, not even the other settings of that
change. With `automatic` beside it, either value, it is the user's word and always counts.

A value out of range is refused before anybody asks whose the language is. Language and
`automatic` go to the settings service in one command, the first one of the change, so
nobody hears of a new language with the old answer to whose it is.

### Without a phone

A watch that knows no phone turns `settings/time.automatic` and
`settings/locale.automatic` on again, whatever turned them off: nobody but the user can
set its clock or choose its language, and the next phone finds both on.
[no_phone.c](../../companion/feature/no_phone.c) does it and nothing else does, whenever
`phone/link`, `settings/time` or `settings/locale` changes. It covers the last phone
forgotten, a start without one, and a switch turned off just as the phone went.

The clock and the zone stay as the phone has set them. The language does not:

| As the last phone goes | The language |
| --- | --- |
| It was the phone's, `automatic` 1 | `CONFIG_JANUS_SETTINGS_DEFAULT_LANG` |
| The user had chosen it, `automatic` 0 | Stays, and `automatic` is 1 |

A language that the user chooses while there is no phone stays too, although
`automatic` is 1 then. The rule is therefore for the moment a phone goes, and a start
without a phone changes no language. "Unavailable", as long as the bonds are not read,
is not "no phone known": a phone that the watch still has would lose the user's choices
at every start.

### History of activity

The [activity history](services.md#activity-history) of the health service keeps
15-minute buckets for at least 7 days, in memory and in a storage log, for phones that
were away. It belongs to the service, not to the link: it works without a phone.

### Ring the phone

`phone/find` goes to the session whose phone can ring, as [the question](#ask-the-phone)
`COMPANION_RING`. The feature turns the answer into the command's result: `DC_ENODATA`
without such a phone and when the session ends first, `DC_ETIMEOUT` if the phone says
nothing, `DC_EBUSY` if it refuses or too many wait.

## Pairing and the user

Pairing is Bluetooth's, with a comparison of numbers. `link/` runs it, the phone
service carries it to the data center, window management shows it:

```mermaid
sequenceDiagram
    participant B as Bluetooth
    participant L as link
    participant D as Phone service, data center
    participant U as Panel with the question
    B->>L: Confirm 482913
    L->>D: phone/pairing: asking, 482913
    D->>U: Panel over everything, lights the screen
    U->>D: phone/pair_reply: yes
    D->>U: phone/pairing: waiting
    D->>L: Confirm
    B->>L: Paired and bonded
    L->>D: phone/pairing: done
```

| Topic | Kind | Content |
| --- | --- | --- |
| `phone/link` | State | Unavailable, no phone known, known but away, or connected. Which platform, the phone's name |
| `phone/features` | State | For each [feature](phone-features.md#the-topic), whether the phone can do it now, and why not |
| `phone/pairing` | State | Whether somebody may connect: idle, asking with the six digits and until when, waiting for the phone, done, failed |
| `phone/pair_reply` | Command | Yes or no from the panel |
| `phone/forget` | Command | Delete the bonds of all phones, disconnect |
| `phone/find` | Command | Ring the phone. Not available without a session that offers it |
| `phone/locate` | State | The phone looks for the watch, until when |
| `phone/locate_stop` | Command | The watch was found: stop drawing attention |

The [phone service](../../services/phone/) owns `phone/pairing`, `phone/pair_reply` and
`phone/forget`. The companion publishes `phone/features`
and `phone/link`:
unavailable until the endpoint's `known` has come for the first time, connected while a
session is past its greeting, and otherwise what `known` said last. A pairing and
`phone/forget` change it without a session, through the same call.

An app that asks to be forgotten needs no topic. Its session ends with
`companion_session_forget()`, and the link deletes the bond of this one phone. The others
stay paired.

A phone that goes away, a refusal and a timeout all end in `failed`, and
the panel closes. It says a word only if the watch's user had said yes and nothing came of
it. The panel comes only for a request from Bluetooth. Nothing on the
screen can start a pairing by itself.

A web page or an app that asks for the serial service
([session](link-session.md)) is asked about on the same two topics, with the same
panel and the same words: the user compares a number, whoever shows it. It has no yes of its
own to wait for, so `done` comes right after the user's. The words do not say who asks, as
nothing proves what a client calls itself.

[`link/pairing.h`](../../link/include/link/pairing.h) is what the link has of it:
calls to ask, to say that it is over and to load the bonds. It knows no topic.
[`phone.c`](../../services/phone/phone.c) gives it these calls. The question itself is
[`ask.c`](../../services/phone/ask.c)'s, which the serial service's client has too, also in a
JanusOS without the companion. It publishes the topics, all on the system work queue.

### What is refused

The link looks at the request before anybody is asked. Legacy pairing, a phone
that does not bond and one without a screen and a yes are refused, as they cannot
compare numbers. So is a request while another pairing is under way, and one within
3 s after a pairing ended: the watch still says how that one went. The watch asks
its user for nothing else, so a stranger nearby can bring up the panel by asking.
There is no other limit to that than the 3 s and the user's no.

### Time

Bluetooth gives up a pairing in which nothing happens for 30 s, without a word to
the application on the other side. The link is a little faster, 29 s after the
number was there, so that both sides hear of it:

| After 29 s | What the link does |
| --- | --- |
| The watch's user has not answered | Refuses the pairing. The connection stays |
| The watch's user said yes, the phone's nothing | Ends the connection, the only thing Bluetooth leaves to say then |

The limit of 20 s for a client that subscribes to nothing stands still during a
pairing and begins again after it. Bluetooth's traffic is fast from the request to
the end.

### Phones the watch knows

The watch remembers `CONFIG_JANUS_COMPANION_PHONES` phones, 4 by default. One more
takes the place of the one paired with longest ago, once its own pairing is
done. Zephyr could replace the oldest by itself, but does so with the request:
anybody nearby could then delete all bonds by asking. So Zephyr gets one place more
(`CONFIG_BT_MAX_PAIRED`), and the link gives up the oldest after a success. The order
is that of the settings file, so it outlives a restart.

A phone that has lost its key, as after a reset, pairs again with a new
comparison. Until that has succeeded the watch keeps the key it has.

A phone that asks for it is forgotten alone, whether it waits for that or not. The
bond goes as soon as the last packet to it is out, or its connection is over.

`phone/forget` deletes all bonds. The companion hears of it first and has a second
to close its session with a reason. `DC_OK` comes after the deletion is in the flash.
`DC_ENOENT` means that the link is not up or the flash failed: the phones may then
be known again after a restart. In a trial run, which leaves `/user` alone, that is
always the answer, though the bonds are gone for that run.

### Where bonds are kept

Zephyr's Bluetooth keeps bonds with Zephyr's settings subsystem and saves
them whenever it likes, on whatever thread it is on. Only the storage thread may
touch the flash. With `CONFIG_JANUS_STORAGE_SETTINGS`, which comes with
`CONFIG_BT_SETTINGS`, the storage puts a store of its own in front of the settings
file. A save by Bluetooth is copied into the table of posted values and returns.
The storage thread writes it into the same file at once, not after the 2 s that
other values wait: if the watch restarted before, only the phone would believe in
the bond.

Reading goes the other way round. `link_start()` brings Bluetooth up, then has
the storage thread load everything under `bt/`, waits for it, and only then
advertises. A phone that has a bond never meets a watch that has not loaded it.

Without `/user`, broken or left alone in a trial run, Bluetooth comes up all the
same and knows nobody. This took a [patch](../../zephyr/patches.yml) to the settings'
file backend. A pairing in a trial run is written when the volume is attached.

### Random numbers and arithmetic

The companion's firmware uses the host's cryptography (`CONFIG_BT_HOST_CRYPTO`)
through PSA from Zephyr's `mbedtls` and `tf-psa-crypto` modules: P-256, AES-CMAC and
AES. The watch's controller does none of it. On the watch the random numbers come
from the chip's generator, in QEMU from Zephyr's test generator, which is not random.
The encryption of packets stays the controller's.

## Threads and memory

| Thread | Does |
| --- | --- |
| Bluetooth receive | Copies a packet into the session's queue. Never waits for the companion's work |
| `companion`, below the GUI | All protocol code, all sending, all data center callbacks of the companion |
| Services | Handle commands as from any other caller |

The queue holds one window of the longest packets, and some short ones for CREDIT, which
needs none. As the protocol gives credit only for packets it has finished with, a
correct phone cannot overrun it. One that does loses the session. Messages are put
together in one buffer per channel, of the size announced in Hello.

Everything a session needs is allocated once, by `companion_start()`: the queue and
the protocol's `session_size`. Nothing in `companion/` allocates while a session runs.
The data center does for its subscriptions and commands, as for any other
caller. nanopb decodes into structures of a fixed size on the companion's stack, with the
limits of the `.options` file beside each schema. The buckets of a history page are
written one by one into the message instead.

| Memory | Size with the defaults |
| --- | --- |
| Stack, `CONFIG_JANUS_COMPANION_STACK_SIZE` | 5 KB |
| Queue, `CONFIG_JANUS_COMPANION_WINDOW` packets of `CONFIG_JANUS_COMPANION_PACKET_MAX` | 2.4 KB |
| Session, two messages in and one and a half out of `CONFIG_JANUS_COMPANION_MESSAGE_MAX` | 8 KB |
| Covers, the one shown and the one that comes, of `DC_COVER_MAX` each, in PSRAM on a watch | 64 KB |

## Power

An idle session costs what its connection costs. The link asks for long intervals
with peripheral latency when no packet has moved for 2 s and the screen is off. The
companion never polls. It asks for more of what the phone plays
[only while somebody looks](now-playing.md#from-the-player-to-the-topics). Events wait for
the shortest time the phone asked for, `CONFIG_JANUS_COMPANION_EVENT_MIN_MS` at least.
While nobody is connected, no protocol runs, and only three topics are subscribed to,
`phone/link`, `settings/time` and `settings/locale`, for
[a watch without a phone](#without-a-phone). They change when a user does something.

## Add Gadgetbridge

This is what the design was checked against. Gadgetbridge's protocol for
open watches, that of Bangle.js, sends lines of text over the Nordic UART service:
`GB({"t":"notify",...})` to the watch and JSON objects back. It has no requests with
answers, no versions and no flow control.

| It has | It becomes |
| --- | --- |
| Nordic UART service, name prefix | A second endpoint in `link/` |
| Lines ended by `\n`, split over any number of writes | `input()` puts lines together in its session memory |
| `setTime(...)`, `E.setTimeZone(...)` | Time feature, with an offset and no zone name |
| `{"t":"status","bat":57}` | `changed()` with `COMPANION_BATTERY` |
| `{"t":"act","stp":12,...}` and its interval | `changed()` with `COMPANION_TODAY`. Today's steps, less those told before |
| `{"t":"actfetch","ts":...}` | Activity feature, history from a moment on |
| `{"t":"find","n":true}` | Device feature, draw attention |
| `{"t":"findPhone","n":true}` | `ask()` with `COMPANION_RING`, for `phone/find`. No answer comes, so it is answered once it is sent |
| `{"t":"musicinfo"}`, `musicstate` | Media feature, with the last of each put together into one state |
| `{"t":"music","n":"next"}` | `ask()` with `COMPANION_MEDIA` |
| `{"t":"notify"}`, `call`, `weather` | Features that our protocol has as drafts. The feature comes first, then both adapters |

[`tests/companion/lines.c`](../../tests/companion/lines.c) is a second, tiny protocol of
text lines that uses four features, on an endpoint beside ours. It exists to keep this
door open: a change that ties features or host to our format breaks it.

## Alternatives not taken

- **Standard GATT services** for time, battery and heart rate. They are fine for
  what they cover, each has its own rules, and none has a history or settings.
  They can be added as endpoints for other clients.
- **MCUmgr/SMP** from Zephyr. It has requests and answers and a transport, but no
  events, no request from the watch and no limits per session. It is made for
  management of a device by a tool.
- **CBOR** instead of protobuf. It is as compact. Protobuf has one schema that
  generates both sides, which matters more for two repositories.
- **L2CAP channels** instead of GATT. They have credit of their own. Phones' support
  differs and the simulators' is thin. The packet layer hides the choice: a later
  version can offer a channel for long transfers without a change above it.

## Verification

| Level | Where |
| --- | --- |
| Packets, messages and payloads against the [vectors](../../companion/vectors/) | `tests/companion/` |
| Features with real services and a simulated phone in memory | `tests/companion/` |
| The link alone, with an [echo](../../tests/support/companion_echo.c) in place of `companion/`: advertisement, refusals, pairing, bonds over restarts, MTU, a full window, lost connections, the web page beside it. QEMU with a virtual radio, the phone played by [`tools/companion/phone.py`](../../tools/companion/phone.py) | [`tests/scripts/companion_link.py`](../../tests/scripts/companion_link.py), CTest `qemu_link_*` |
| Bonds through the storage thread | [`tests/services/test_zephyr_settings.c`](../../tests/services/test_zephyr_settings.c) |
| Who listens, the permission to sleep, and that the watch can be found again whenever a connection ends | [`tests/bluetooth_pm/`](../../tests/bluetooth_pm/) |
| JanusOS as it is in QEMU with the same phone: a pairing, every service of the protocol, a restart, forgetting | The same script, CTest `qemu_link_whole*` |
| The app in the Android emulator against the firmware in QEMU | The app's repository |
| Range, power, pairing with real phones | Only on a watch |
