# The link's session

Who may use the web page's serial service, in JanusOS and in JBM. Everything that service offers
is behind one gate: writing firmware, reading the flash, the log and the crash record, JBM's
screen and menu, restarting the watch. The gate opens for a client that the watch's user has
allowed once, by comparing one number of six digits on both screens. The same client is known
again after a lost connection and after a restart into the other program, without a question.

This document is the contract. The watch's side is [`dfu/session.c`](../../dfu/) with its gate in
[`dfu/rx.c`](../../dfu/rx.c). A client can be written from this document and the
[shared vectors](../../dfu/vectors/README.md) alone.
[`tools/link/session.py`](../../tools/link/session.py) is a small reference implementation, and
[`session.js`](../../tools/webota/src/session.js) is that of the repository's own
[page](firmware-update.md#the-page-and-the-gate). The phone's companion service has Bluetooth's own pairing instead ([companion link](companion.md)).

## Why it is made like this

- **The number is compared as Bluetooth's numeric comparison does it.** The watch commits to its
  nonce before it sees the client's. Somebody in the middle therefore gets one try in a million,
  and each try shows on the watch.
- **Every message is sealed.** The serial service has no encryption of Bluetooth's own, and a
  browser cannot be made to ask for it on every system. A connection without encryption can be
  listened to, written into and taken over. A backup has the phones' keys in it. Trust in the
  connection, or a checksum without encryption, would not be enough.
- **AES-256-GCM, P-256, HMAC and HKDF with SHA-256**, because a browser's Web Crypto has them all,
  and PSA Crypto on the watch too.
- **One secret, K**, is what trust is. Whoever proves that it has K is the client that was allowed.
  K never goes over the air on this service. Only [the app of a paired
  phone](#an-app-of-a-paired-phone) is given one, over the encrypted companion's service.

## Words

| Word | Meaning |
| --- | --- |
| Client | The web page, or an app on a phone, on the serial service |
| K | The 32 bytes of the session key, the same on both sides |
| Trusted | This connection has shown that it has a K the watch's user allowed |
| Plain | A message in frames of category 1, as SiFli's protocol has them |
| Sealed | A message encrypted and authenticated, in frames of category 2 |
| Number | The six digits both screens show |

In the formulas `|` joins bytes, and text in quotes is its ASCII bytes, without a length or a
zero after it. All numbers in messages are little-endian. Points and secrets of P-256 are
big-endian, as SEC 1 writes them. `HMAC(k, m)` is HMAC-SHA-256.

## Frames

Each write to the characteristic and each notification is one frame. `mtu` is the most bytes one
carries, the ATT MTU less 3.

| Bytes | Field |
| --- | --- |
| 1 | Category: 1 plain, 2 sealed. Any other frame is dropped |
| 1 | Flag: 0 whole, 1 first, 2 middle, 3 last |
| 2 | Only with flag 0 and 1: the length of everything the frames carry together |
| the rest | The bytes |

What category 1 carries is a message:

| Bytes | Field |
| --- | --- |
| 2 | Message id |
| 2 | Length of the body |
| the length | Body |

What category 2 carries is a sealed message, `24 + n` bytes for a message of `n`:

| Bytes | Field |
| --- | --- |
| 8 | Sequence number |
| n | Ciphertext of the whole message, id and length included |
| 16 | GCM tag |

A message has at most 4372 bytes, so a sealed one has at most 4396. The length in the frame counts
the sequence number and the tag.

Putting frames together, both sides:

- One message at a time comes in from the other side. A whole or first frame of either category
  drops what was not finished.
- A middle or last frame continues only what a first frame *of the same category* began. One that
  does not belong to it, or that has more bytes than the length leaves, drops the message.
- The message is complete at the last frame, if exactly the stated length has come. Otherwise it
  is dropped.
- Bytes after the stated length of a whole frame are ignored. A whole frame with fewer is dropped.

Whatever is dropped gets no answer.

## Keys

`PAIR` is the first 67 bytes of the body of the client's PAIR message as it was sent. `B` is the
watch's public key in 65 bytes. `Na` is the client's nonce, `Nb` the watch's, 16 random bytes each.
`Z` is the shared X coordinate of the ECDH, 32 bytes.

| Value | Formula | Bytes |
| --- | --- | --- |
| Commitment | `SHA-256("commit" \| PAIR \| B \| Nb)` | 32 |
| T | `SHA-256("janus link 1" \| PAIR \| B \| Na \| Nb)` | 32 |
| Number | the first 4 bytes of `SHA-256("number" \| T)` as a little-endian number, modulo 1000000 | six digits |
| K | `HKDF-SHA-256(secret = Z, salt = T, info = "janus link 1 key", 32 bytes)` | 32 |
| id | the first 8 bytes of `HMAC(K, "id")` | 8 |
| Proof | `HMAC(K, "proof" \| Na \| Nb)` | 32 |
| Client's sending key | `HMAC(K, "to watch" \| Na \| Nb)` | 32 |
| Watch's sending key | `HMAC(K, "to client" \| Na \| Nb)` | 32 |

The number is shown with its leading zeros, always six digits, with a small gap after the third.

The two sending keys belong to one connection and one direction. They come from the `Na` and `Nb` of
that connection, whether these were exchanged in a pairing or in a resumption. They are thrown away
with the connection.

A public key is an uncompressed point: 65 bytes, the first is 4, then X and Y. Both sides check the
length, the first byte and that the point is on the curve, before they use it. Web Crypto also takes
a compressed point, so check the length and the first byte yourself.

With Web Crypto K never has to be readable by the page. Import `Z` as an `HKDF` key and derive K
as `{ name: 'HMAC', hash: 'SHA-256', length: 256 }` with `extractable` false and the usage `sign`.
Without `length` the key would have 512 bits and nothing would match. Every value from K is then a
signature.

## Sealing

A message is sealed with AES-256-GCM under the sender's key of this connection.

- The first message each side seals in a connection has the sequence number 1, each further one
  the next. A message that is sent again gets a new number.
- The nonce has 12 bytes: four zeros, then the 8 bytes of the sequence number as they are sent.
- There is no additional data. The tag has 16 bytes.

The receiver takes a sealed message only if all of this holds, in this order:

1. It has at least 28 bytes: the sequence number, a message's head and the tag.
2. Its sequence number is greater than that of the last one taken. Before the first the last is 0.
   Gaps are normal: a write can be lost.
3. The tag is right.

Then its sequence number becomes the last one taken. A message that is not taken changes nothing, is
not answered, and is counted. After 8 in a row the receiver ends the connection. The client comes
back with RESUME. One that is taken sets the count to 0.

## Messages

| Id | Message | From | Sent |
| --- | --- | --- | --- |
| 0x88 | DEVICE_INFO | Client | Plain before trust, sealed after |
| 0x89 | DEVICE_INFO_RSP | Watch | As it was asked |
| 0x99 | PAIR | Client | Plain |
| 0x9a | PAIR_REPLY | Watch | Plain |
| 0x9b | PAIR_NONCE | Client | Plain |
| 0x9c | PAIR_NUMBER | Watch | Plain |
| 0x9d | SESSION | Watch | Sealed |
| 0x9e | RESUME | Client | Plain |
| 0x9f | RESUME_REPLY | Watch | Plain |

All other messages, those of [`dfu_internal.h`](../../dfu/dfu_internal.h), are only taken and only
sent sealed, on a trusted connection. A sealed message of the ids 0x99 to 0x9f is ignored by the
watch.

Bytes after the fields named here are ignored. A field called spare is sent as 0 and not looked
at. Every answer begins with a result. Anything but 0 ends the exchange it belongs to, and the
fields marked "only with 0" are then missing.

### PAIR, 67 bytes

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 1 | Version: 1 |
| 1 | 1 | Who asks: 1 a web page, 2 an app on a phone. Only for the words on the watch. The watch asks for any other value too, without saying who |
| 2 | 65 | The client's public key, made for this one exchange |

### PAIR_REPLY, 103 bytes, or 6

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 2 | Result |
| 2 | 1 | The highest version the watch speaks: 1 |
| 3 | 1 | Spare |
| 4 | 2 | With NOT_READY: the seconds after which a PAIR can be taken, as far as the watch knows, at least 1. Otherwise 0 |
| 6 | 65 | Only with 0: the watch's public key, made for this one exchange |
| 71 | 32 | Only with 0: the commitment |

| Result | Why |
| --- | --- |
| 0 | Go on with PAIR_NONCE |
| 2, invalid | The message is too short, its version is not one the watch speaks, or the key is no point of the curve |
| 4, not ready | No question can be asked now ([limits](#limits)) |

A client whose version the watch does not speak gets result 2 and a lower version. It uses that one if
it can, or tells its user to update.

### PAIR_NONCE, 16 bytes

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 16 | Na |

### PAIR_NUMBER, 20 bytes, or 4

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 2 | Result |
| 2 | 2 | Only with 0, otherwise 0: the seconds the watch's user has to answer |
| 4 | 16 | Only with 0: Nb |

| Result | Why |
| --- | --- |
| 0 | The watch shows the number and asks |
| 2, invalid | PAIR_NONCE was too short. The exchange is over |
| 4, not ready | The question cannot be shown now. The exchange is over |
| 12, unexpected | There was no PAIR before, or too long ago |

The client first compares the commitment with the one it makes from `PAIR`, `B` and `Nb`. If they
differ, somebody is in between: it ends the connection, shows no number and says so. Otherwise it
shows the number and waits for SESSION.

### SESSION, 4 bytes, always sealed

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 2 | Result |
| 2 | 2 | Only with 0, otherwise 0: the seconds the watch keeps K once the connection has ended |

| Result | Why |
| --- | --- |
| 0 | Allowed: the connection is trusted, and K is to be kept |
| 11, refused | The user did not allow it |
| 0x81, nobody | Nobody answered in time |

It is the first message the watch seals, so its number is 1. Only the watch the numbers were
compared with can seal it. A plain SESSION is not one. After a refusal both sides throw this K
away, and the watch still has the one from before, if there was one. The client ends the connection.
The watch does so itself 2 s later.

### RESUME, 25 bytes

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 1 | Version: 1 |
| 1 | 8 | id |
| 9 | 16 | Na, new for this connection |

### RESUME_REPLY, 52 bytes, or 4

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 2 | Result |
| 2 | 1 | The highest version the watch speaks: 1 |
| 3 | 1 | Spare |
| 4 | 16 | Only with 0: Nb |
| 20 | 32 | Only with 0: the proof |

| Result | Why |
| --- | --- |
| 0 | The watch has this K. The client's first sealed message makes the connection trusted |
| 2, invalid | The message is too short or its version is not one the watch speaks |
| 4, not ready | A question is open on this connection |
| 0x80, not trusted | The watch does not have this K, or no more |

The client compares the proof with its own. If it is wrong, this is not the watch K is for: the client
ends the connection and keeps K. After "not trusted" it throws K away and can go on with PAIR on the
same connection.

### DEVICE_INFO

It is the only message with an answer in the plain, so that a client can see what it talks to. Two of the
flags in the answer are about the session. They are in the byte at offset 348 of the body, which is
there from version 5 of the answer on. The version has 2 bytes at offset 2. The flags say nothing
if the result is 4: the program is still starting, ask again.

| Flag | Meaning |
| --- | --- |
| 0x04 | The program has this gate. Without it, it is an older one that takes plain messages |
| 0x08 | The other program of this watch, JBM or JanusOS, has another Bluetooth address than this one. After a restart into it a browser needs its user to pick the watch again. K stays good |

What came in the plain can be anybody's. A client therefore sends DEVICE_INFO again as its first
sealed message, takes the model, the partitions and the rest from that answer, and says its own
model again. The watch forgets the model said before.

The whole answer is in [info.c](../../dfu/info.c). Every version of it adds to the end of the one before
and moves nothing, so a client reads as much as it knows if the version and the length are at least what
that takes. Version 7 is 1010 bytes. Its last 48, from offset 962 on, are the version of the JBM beside
the JanusOS that answers, padded with NULs: "0.0.2" or "0.0.1-1a2b3c4+debug", without a name before it.

- It is empty where JanusOS does not know it: it [finds none](boot-manager.md#jbms-update-and-the-partition-tables)
  or is a [RAM image](../development/ram-image.md). Empty is never "up to date".
- It is empty as well until JanusOS has looked, [after its first picture](device-info.md#systemboot_manager).
  The answer does not wait for that: the first one is only to see what the watch is, and the sealed one
  usually comes later. A client that finds it empty in a watch's first seconds may ask again, at any time.
- From JBM it is always empty. JBM's own version is the version of the program that answers.

### Everything else without trust

On a connection that is not trusted the watch does nothing for any other message. One that has an
answer gets this answer with the result 0x80, "not trusted", in the plain, and nothing after it: two
bytes, but one in END_IND. The others get none.

| Message | Answered with | Message | Answered with |
| --- | --- | --- | --- |
| 6 IMAGE_START | 7 | 0x82 BACKUP_READ | 0x84 |
| 8 IMAGE_END | 9 | 0x86 BACKUP_END | 0x87 |
| 10 IMAGE_PACKET | 11 | 0x8a VIEW_GET | 0x8b |
| 12 TRANSMISSION_END | 13, one byte | 0x8c ANSWER | 0x8d |
| 21 FILE_INIT | 22 | 0x8e REBOOT | 0x8f |
| 32 INIT_EXT | 33 | 0x90 LOG_SUBSCRIBE | 0x91 |
| 0x80 BACKUP_INFO | 0x81 | 0x93 CRASH_GET | 0x94 |
| 0x95 SHELL_RUN | 0x96 | 0x97 RESOURCE | 0x98 |

A client that has read flag 0x04 never sees these. A web page from before the session shows their
code to its user.

On a trusted connection the watch drops every plain message without an answer, DEVICE_INFO, PAIR and
RESUME included. To start over, a client ends the connection.

## A connection, step by step

```mermaid
sequenceDiagram
    participant C as Client
    participant W as Watch
    C->>W: DEVICE_INFO
    W->>C: DEVICE_INFO_RSP, flag 0x04
    alt no K, or not this watch's
        C->>W: PAIR (version, who, A)
        W->>C: PAIR_REPLY (B, commitment)
        C->>W: PAIR_NONCE (Na)
        W->>C: PAIR_NUMBER (Nb)
        Note over C,W: both show the number
        Note over W: the user allows it
        W->>C: SESSION, sealed
    else a K kept from before
        C->>W: RESUME (id, Na)
        W->>C: RESUME_REPLY (Nb, proof)
    end
    C->>W: DEVICE_INFO, sealed
    W->>C: DEVICE_INFO_RSP, sealed
    Note over C,W: everything else, sealed
```

The watch's states, for each connection:

| State | Takes | Becomes |
| --- | --- | --- |
| Open | DEVICE_INFO, PAIR, RESUME | Paired by PAIR, resuming by RESUME, if the answer is 0 |
| Paired | The same, and PAIR_NONCE | Asking by PAIR_NONCE. Open after 10 s. PAIR and RESUME begin again |
| Asking | DEVICE_INFO. PAIR and RESUME get "not ready", PAIR_NONCE "unexpected" | Trusted when the user allows it, else refused |
| Resuming | DEVICE_INFO, PAIR, RESUME, and sealed messages | Trusted by the first sealed message taken, which is handled. Open after 10 s. PAIR and RESUME begin again |
| Refused | Nothing | The connection ends |
| Trusted | Sealed messages | Until the connection ends |

A PAIR or RESUME whose answer is not 0 leaves the connection open. In the states before trust a
sealed message is dropped, but for resuming.

The client's:

| State | Waits for | Then |
| --- | --- | --- |
| Connected | DEVICE_INFO_RSP | Without flag 0x04 there is no session, all is plain as before. With it, RESUME if it has a K, else PAIR |
| Pairing | PAIR_REPLY, then PAIR_NUMBER | Checks the key, then the commitment, and shows the number |
| Comparing | SESSION, sealed, for the seconds PAIR_NUMBER gave and 10 more | With 0 keeps K and is trusted |
| Resuming | RESUME_REPLY | Checks the proof and is trusted |
| Trusted | Sealed messages only | A plain one is dropped |

A client gives each other answer 10 s. The watch needs some tenths of a second for the elliptic curve.
If an answer does not come, or does not hold, the client ends the connection, says why and offers to
try again. It never asks again by itself after a question was refused or not answered: the watch
would light up again and again.

## Limits

| Limit | Value |
| --- | --- |
| Questions at a time, on the whole watch, a phone's pairing included | 1 |
| Time to answer a question | 29 s |
| After a question no other one for | 3 s |
| After a PAIR that was taken no other one for, also if its key was then refused | 3 s |
| Questions in a row not allowed, after which none is asked for 10 min | 3 |
| PAIR_NONCE after PAIR_REPLY, the first sealed message after RESUME_REPLY | 10 s |
| Sealed messages in a row not taken, after which the connection is ended | 8 |
| A connection to the serial service without trust, from its first subscription on | 90 s, or until the question open then is over |
| An answer that the client's radio does not take, after which the connection is ended | 3 s |
| All that the watch sends for one message of a client without trust, the same | 5 s |
| K after the end of its connection | 10 min and 4 restarts |
| Only RESUME and no PAIR, after a restart with a K handed over, until the client is back | 2 min |

A question counts as not allowed when the user refuses it, when nobody answers, and when the client
goes away while it is open. One that is allowed sets the count to 0, and so does a restart. The watch
gives the seconds that are left in PAIR_REPLY.

The 90 s are there because the watch takes one connection at a time, so that whoever has it keeps
everybody else out. They go on when the client unsubscribes and subscribes again. They do not apply to
a phone that has paired and is on an encrypted connection, where the companion's service is in use.

Both sides have one K for the other. A new one that was allowed replaces it. The time and the
restarts are counted from the last connection that was trusted with it. While that connection lasts K
does not grow old. A client throws K away when its user disconnects, when the watch says "not
trusted", and after 10 minutes without a connection.

## Over a restart

The program that is about to restart the watch leaves K for the next one in the last bytes of the
[log RAM](memory.md), which keeps its content over a reset and loses it with the power. The next
program takes it as it starts and wipes it. A record that does not check out is wiped as well.

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 4 | "JLK1" |
| 4 | 32 | K |
| 36 | 2 | The seconds K has left |
| 38 | 1 | The restarts since the client was last trusted, this one included |
| 39 | 1 | Bit 0: JBM is to use its own address. No address is in the record |
| 40 | 4 | Spare |
| 44 | 4 | CRC-32 (IEEE 802.3) of the 44 bytes before |

It is written in one place, as the link is stopped before a planned restart. `link_stop()` is told
which program comes next, and leaves nothing for the watch's own firmware or as the watch powers off.
A crash or the watchdog leaves none either. The client then compares a number once more. JBM on its way
to JanusOS starts no radio and leaves the record where it is.

## Three addresses

A phone that is paired comes back to the watch's address by itself. It has a key for that address, and
Android encrypts with it about 0.1 s after it has connected. A program that does not know the phone has to
refuse. The phone then hangs up, takes the watch for one that has lost its bond, and may throw a good key
away. A browser remembers the address that its user picked. So who answers where depends on what the
program knows:

| Program | It is at | Because |
| --- | --- | --- |
| JanusOS, installed | The watch's first address, always | It has the bonds |
| JBM while no phone is paired | The first one as well | No phone can take it for something else, and the page finds the watch again by itself after every restart, from the first installation on |
| JBM while one is | A second one, which is JBM's alone | It knows no bond |
| JanusOS as a [RAM image](../development/ram-image.md) | A third one, a new one at each start | It knows no bond of the installed JanusOS, and one made with it ends with it. At an address it had before, or that another image had, a phone could have a key |

Flag 0x08 of DEVICE_INFO says before a restart that the program after it is somewhere else, in both
directions. The page's user then picks the watch again, once on the way into JBM and once on the way
back.

| Program | It goes by |
| --- | --- |
| JanusOS, for its flag and bit 0 of the record | Its bonds. If its storage cannot be read there may be one, unless the boot record knows of no `/user` that JanusOS has formatted (`user_ready`) |
| A RAM image, for the same two | Nothing: both are always set. Its own address is never JBM's, and it cannot tell whether a phone is paired with the installed JanusOS |
| JBM with a record | Bit 0: what the program before has told the client. One JBM hands it on to the next |
| JBM without one, opened by the keys or after a crash or failed starts | `user_ready` in the boot record. JBM reads no file system, and the bonds are in one. A watch that JanusOS has run on is then at the second address even if no phone is paired. If the boot record cannot be read either, at the first |

All three are static random addresses. The first two are made from the chip's unique ID, so they are the
same at every start. With `lo` = CRC-32(ID) and `hi` = CRC-32(ID) begun with `lo`, the first one is `lo` in
little endian and then the low 16 bits of `hi`. The second is made the same way of `lo'` = CRC-32("JBM")
begun with `hi`, and `hi'` = CRC-32(ID) begun with `lo'`. The third is 48 random bits of the system's
generator, and is written down nowhere. The two top bits of each are set, as a static address has them. An
image that gets no random number has no link: it says so in the log and does not fall back to an address of
the watch's.

### After a load into RAM

JBM cannot say where the image will be: its flag 0x08 is about the installed JanusOS. A client that
has sent a program for RAM (image 10) therefore always looks for another device than the one it is
connected to, and never for one it remembers:

- A web page asks its user to press Connect and pick "JanusOS". What it knows about the watch's other
  two addresses stays as it is.
- An app or a script looks for the serial service or the name, connects without a bond, and does a RESUME
  with K.

The name and the service are only a hint, as anybody can send them. The proof of K tells whether it is this
watch. From the image back into JBM it is as from an installed JanusOS with flag 0x08: JBM is at its second
address, which an app gets as `boot_address`.

## An app of a paired phone

The user of a paired phone has compared a number while pairing, and is not asked again. The app
gets K from [`update.Begin`](companion-protocol.md#update-0x0021) of the companion's service, which
Bluetooth encrypts and which only a paired phone can use. From there on the app is a client like any
other:

1. It subscribes to the serial service on the same connection, and does a RESUME with K and the
   sealed DEVICE_INFO.
2. It sends REBOOT with 1, into JBM. The companion's session closes with `RESTART`.
3. It looks for the serial service at `boot_address`, or by the service alone where the system shows
   an app no addresses, connects without the bond and does a RESUME. The proof tells whether it is
   this watch.
4. It installs as the web page does. The watch restarts into JanusOS, where the phone comes back
   with its bond.

K is the same kind of K as one that was compared: there is one, it lasts as long and over as many
restarts, and a new one replaces it. The watch also throws it away when the phone is forgotten, on
either side.

## Old and new together

| Client | Watch | What happens |
| --- | --- | --- |
| New | New | As above |
| New | Program without flag 0x04 | Plain messages, as before. A web page says that this watch's connection is not protected yet. An app does not update such a watch |
| Old | New | It sees the model and the version. Everything else gets 0x80, and nothing is done |
| New, with K, after a restart into an older program | Without flag 0x04 | Plain. The older program does not touch the record, which grows old or is taken by the next newer one |

The flag is only a hint. Whoever removes it on the way makes a client send plain messages, which
the watch refuses.

## Result codes

| Code | Name | Used here for |
| --- | --- | --- |
| 0 | `DFU_ERR_NONE` | Done, or taken |
| 2 | `DFU_ERR_PARAMETER_INVALID` | A message too short, a version or a key that is not taken |
| 4 | `DFU_ERR_NOT_READY` | Not now |
| 11 | `DFU_ERR_USER_REJECT` | Refused on the watch |
| 12 | `DFU_ERR_UNEXPECT_STATE` | Not what belongs here |
| 0x80 | `DFU_ERR_NOT_TRUSTED` | No trust, or no such K |
| 0x81 | `DFU_ERR_NOBODY` | Nobody answered the question |

Those from 0x80 on are ours, past SiFli's.

## In the watch

`dfu/session.c` has the states, the keys and the limits. It knows neither Bluetooth nor a screen, and
like the rest of `dfu/` it takes no lock, starts no timer and is called on one thread at a time.
[`dfu/session.h`](../../dfu/include/dfu/session.h) is its interface. Whoever runs the link gives it
these calls, once, before `dfu_rx_start()`:

```c
struct dfu_session_ops {
	/* Uptime in ms */
	int64_t (*now)(void *user);
	/* len random bytes fit for keys. 0, or <0: then there is no pairing and no resumption */
	int (*random)(void *buf, size_t len, void *user);
	/* The seconds until the watch can ask a question, 0 if it can now: its one place for them */
	uint32_t (*wait)(void *user);
	/* Show number, 0 to 999999, and ask whether who, DFU_SESSION_*, may connect. 0, or <0 */
	int (*ask)(uint32_t number, uint8_t who, void *user);
	/* The question is over: allowed, or not, for whatever reason. After each ask() that gave 0 */
	void (*over)(bool allowed, void *user);
	/* The connection is trusted from now on, or no more, as it has ended */
	void (*trusted)(bool trusted, void *user);
	/* Whether the other program is at another address, for DEVICE_INFO. May be NULL: it is not */
	bool (*moves)(void *user);
	void *user;
};
```

and makes these:

| Call | When |
| --- | --- |
| `dfu_session_set(ops)` | Once. Without it no client is ever trusted |
| `dfu_session_answer(number, allow)` | The user's answer. It does nothing if this number is not what is asked now |
| `dfu_session_poll()` | At the uptime it gave last, for the limits that are times. It gives the next one |
| `dfu_session_done()` | After each input and poll: whether the connection is to be ended |
| `dfu_session_trusted()`, `dfu_session_asking()` | For the 90 s, which are the link's to count |
| `dfu_session_new_key(key)` | A K for a client that is trusted on another way: the app of a phone with a bond asks for it over the companion's encrypted service |
| `dfu_session_save(record)`, `dfu_session_restore(record)` | Before and after a restart. Where the record lies is the link's business |
| `dfu_session_forget()` | K is no longer good, as when a phone is forgotten |

[`link/client.c`](../../link/) is the one that gives them on the watch. It ends the connection
that `dfu_session_done()` is about, and it hands the question on to the program, which has the
screen ([`link/client.h`](../../link/include/link/client.h)): `ask()` and `over()` as here, but
called without the link's lock, and `link_client_reply()` for the user's answer, from any thread. A
program that shows no question lets no new client in.

| Program | Who shows the question | How it is answered |
| --- | --- | --- |
| JanusOS | The panel of a phone's pairing ([system surfaces](system-surfaces.md#phone-panels)), by [`ask.c`](../../services/phone/ask.c) of the phone service | Allow, or Don't allow or the crown |
| JBM | A [screen of its own](boot-manager.md#who-may-connect), in English like the others | The same two buttons, or both keys held for a second to allow, for a watch whose touch does not work |

Both light a dark screen and run the motor once. Neither names the client, although PAIR says page or
app: nobody can prove it, and the number is what counts.

A phone's pairing (`link/pairing.c`) asks the same user on the same screen. Both take the watch's one
place for a question in `link/question.c`, the pairing from its request on, and give it back as the
question is over. The 3 s begin then, whoever is next. The 90 s, the restart and which address it is
are in `client.c` too, the addresses themselves in `link_bt.c`. The record lies at the end of the log RAM's crash slot
([`logram_leave()`](../../logram/include/logram/logram.h)).

The random bytes are the system's own (`sys_csrand_get()`, from the chip's generator), without a
word to the Bluetooth controller. If it fails there is no pairing. QEMU has no such generator and takes
Zephyr's for tests. A build for a watch with that one stops at a `BUILD_ASSERT` in `client.c`, and a
release refuses it as well.

Whoever is not trusted can still make the watch work, so all of that is bounded. Writes wait in a queue
of 32, and more are lost. The link's thread serves such a client below the priority of the screen's,
because a PAIR and its PAIR_NONCE cost two multiplications on the curve. It holds the link's lock
meanwhile, and does not wait for the Bluetooth host without an end: a radio that acknowledges nothing
keeps the host's buffers, and the watchdog would take the wait for a hang.

The gate is one test at the start of `dispatch()` in `dfu/rx.c`, ahead of every message id, and one in
`dfu_send()`, behind which the log and JBM's screen send too. The player of recordings
(`dfu_replay()`) stands in for a client on the same computer, not for one on the air. It is trusted and
stays plain.

Three options are for tests. Their names have the word TEST, which a release refuses
([Releases](../development/release.md)):

| Option | What it does |
| --- | --- |
| `CONFIG_JANUS_LINK_TEST_KEY` | 64 hexadecimal digits: a K that RESUME always finds, without a time limit. For scripts nobody watches. The messages and the checks are the same |
| `CONFIG_JANUS_LINK_TEST_ANSWER` | The question and its number are printed on the console and answered there with `y` or `n`, beside whoever else shows it. What was typed before the question does not count. For scripts in QEMU, and for a board without a screen, touch or keys |
| `CONFIG_JANUS_LINK_TEST_PEER` | A public Bluetooth address, such as `00:00:5E:00:53:AF`. The client whose connection comes from it is answered with a yes at once. Nobody is at the watch, and no console is needed. Everybody else is asked about as ever |

A key for tests is as good as a yes at any time: who has it can write that watch's firmware. Give each
board one of its own, in a configuration file outside the repository. The one in
`tests/support/link_test.conf` is public and for QEMU only.

`CONFIG_JANUS_LINK_TEST_PEER` is compared with the address of the connection that asks
(`link/client_test_peer.c`), and only as a public one. The yes goes the way of the user's: the question
is shown for a moment, the client gets the same messages, and JBM counts it as
[a client let in](boot-manager.md#who-may-connect). The log has a warning that the option did it, without
the address. What is no address stops the build. An address proves nothing, as any radio can say that it
has it: such a watch is open to whoever knows the address, so keep that in a file outside the repository as
well. Leave `CONFIG_JANUS_LINK_TEST_ANSWER` out for a watch without a cable: its console's pin, which
nothing drives, could type a `y`.

## What it does not protect against

- A user who allows without comparing the numbers.
- Other apps on a phone that has a bond: they share its encrypted link.
- A stranger who keeps the watch's one connection busy, 90 s at a time.
- A radio made to disturb. One that acknowledges nothing and goes on asking can make the watch restart. It
  gets nothing by it. Zephyr's `att.c` waits up to 30 s for a buffer for each response, on the queue that
  receives, and the answer to the next HCI command does not come through in time. The way out would be
  a change there: to wait about a second, and not again on a channel where that has failed once.
- Whoever holds the watch in their hands.
- The way from the watch's own firmware to JBM, which that firmware does not protect.
- What anybody can see: that there is a watch, its model and version, and how much is sent when.
