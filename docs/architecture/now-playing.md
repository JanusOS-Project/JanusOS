# Now Playing

The watch as a remote control for what the phone plays: title, artist, cover, position,
the line being sung, and play, pause, next, previous and the volume.

This is the way from the player on the phone to the watch's topics and back. No page of the
watch uses the topics yet.

## From the player to the topics

```mermaid
flowchart LR
    P[Player on the phone] --> A[Janus app]
    A <-->|"media (0x0011)"| C["companion/<br/>feature/media.c"]
    C -->|phone/music, phone/cover| D[("Data center")]
    D -->|phone/music_ctl, phone/music_follow| C
```

The protocol is [`media`](companion-protocol.md#media-0x0011). The feature keeps the last state
and one cover, and publishes both as topics. It does not know where a line of the lyrics
comes from.

| Topic | Kind | |
| --- | --- | --- |
| `phone/music` | State | What plays, with the position at a moment of the watch's uptime |
| `phone/cover` | State | Which cover the watch has, and its size |
| `phone/cover_read` | Query | Its bytes, into the caller's buffer |
| `phone/music_ctl` | Command | Play, pause, next, previous, volume |
| `phone/music_follow` | Command | Whether somebody looks |

| `phone/music.state` | |
| --- | --- |
| `DC_MUSIC_NO_PHONE` | No phone is connected, or it cannot tell |
| `DC_MUSIC_NOT_ALLOWED` | The app may not see what plays. The phone's user can allow it there |
| `DC_MUSIC_NOTHING` | Nothing plays |
| `DC_MUSIC_TRACK` | There is a track, playing or paused |

The position is not sent every second. The phone says where the track was at a moment, and who
shows it counts on from there while it is seen.

**Following** is on only while somebody looks: with what plays in front and the screen lit. Only
then does the phone send lines and volume, and only then does the watch fetch a cover. Otherwise a
track every few minutes is all the radio has to do.

A session that ends takes the track along: `DC_MUSIC_NO_PHONE`. It takes the cover too, as its
number says something to that phone only.

What the feature makes of a phone that does something else than expected:

| The phone | The watch |
| --- | --- |
| Tells what it plays and does not offer `media` | Shows it. `can_next`, `can_prev` and `can_volume` are 0, and a command gets `DC_ENODATA` |
| Is the second one connected | Its music is refused as busy. What plays belongs to one session until that ends |
| Sends a line though nobody looks | Leaves it out. The line goes away when somebody stops looking: nobody would say when it is over |
| Is slower than the crown | One volume is with it at a time, and the last one of those that come meanwhile follows. The ones between are answered with `DC_OK` and never sent |
| Refuses to be followed | Is not asked again before somebody has looked away |

## The cover

A cover comes as a baseline JPEG of at most 200×200 pixels and 32 KB, in pieces of less than
2 KB on the slower channel, so that a press on "next" passes it. A cover that is no longer the
current one is dropped in the middle. One that is still current when somebody looks away goes on
from there when somebody looks again. A cover that went wrong, with a size that changes, a piece
with nothing in it or none at all, is not asked for again until the phone names another or somebody
looks anew.

The watch has room for two, `DC_COVER_MAX` each: the one that `phone/cover_read` reads, and the one
that comes, which takes its place once it is whole. The bytes come from outside, and the watch has
checked no more of them than how many there are.

## Verification

The feature is tested with [a phone in memory](../development/testing.md#phone-companion): every state,
texts at and over their limits, commands and their answers, a cover in pieces, one replaced in the
middle, one that is too large, broken or never comes, hours in which nobody looks, and a session
that ends at each point. [`qemu_link_whole_music`](../../tests/scripts/companion_link.py) has a phone
play to JanusOS over Bluetooth.
