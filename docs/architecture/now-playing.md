# Now Playing

The watch as a remote control for what the phone plays: title, artist, cover, position,
the line being sung, and play, pause, next, previous and the volume.

The first half is the way from the player on the phone to the watch's topics and back, the second
the page.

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
that comes, which takes its place once it is whole. The bytes come from outside, and nobody has
checked more of them than how many there are before they are decoded.

It is decoded outside the GUI thread, once, into a picture in PSRAM. The page shows it with round
corners over a [blurred, darkened enlargement](control-center.md#the-blurred-ground) of itself.

The decoder is LVGL's copy of TJpgDec ([gui/core/jpeg.c](../../gui/core/jpeg.c)): baseline, gray, 4:4:4,
4:2:2 or 4:2:0. The size that the file names is checked before the first pixel is written, and no
block of the decoder's is outside that size. It works in 4 KB, given once: a file that wants more, a
progressive one and one that ends too early are no pictures. The middle square of the picture becomes
168×168 pixels with alpha for the corners, and the ground 410×494.

[cover.c](../../wm/music/cover.c) decides which pictures there should be, and one job at a time on a
thread below everything that anybody waits for makes them:

- The pictures there are stay until the next ones are complete. Nothing flickers between two tracks.
- A track without a cover, one whose cover is no picture, and one whose cover has not come 3 s
  after the track has a note on a gray tile, on black. The cover replaces it when it does come. In
  the dark those 3 s stand still.
- The thread reads the bytes with `phone/cover_read`. If the phone has sent another cover by then it
  gets `DC_ENODATA`, and the job for the new one follows.
- The end of a job is `music/art`, a state topic of the surface's, handled on the GUI thread. A job is never
  given up. One that ends after the page was left is freed then.
- The pictures, 0.5 MB, go as the page is left. While one is decoded there are 120 KB more.

## The page

As in the player of iOS, on 410×494: the clock at the top right as in Settings, the cover, the
title and the artist, the line being sung, the bar of the position with what has passed and what is
left, and three large buttons. The crown sets the volume, and a bar shows it while it turns.

- A title or an artist longer than its line runs through it, while the page is lit. A line of the lyrics
  does so sooner and faster, as the next one follows in seconds.
- Play and pause change under the finger and change back if the phone refuses, or if it says that
  it has done it and still says otherwise 2 s later. The position stands or goes on from the
  moment of the tap.
- While the crown turns, the volume goes to the phone at most every 100 ms, the last one always, also
  if the page is left or the screen goes dark in between. The phone's own volume is not shown until the
  crown has rested for 1 s. The bar is at the phone's volume at once, without a motion that a turn could
  begin in: the turn would tell the volumes on that way.
- Buttons for what the player cannot do are dim.
- The cover of a paused track is a little smaller.

The page binds the texts to `phone/music` itself. The [controller](../../wm/music/music.c) adds
`music/player`: the phone's word with what the user has asked for on top. A launch has it before [the
page is built](system-surfaces.md#app-manager), so that no picture of it shows where the last visit left
the track. Where the track is follows from the state and the uptime alone
([position.c](../../wm/music/position.c)). One timer, to the next whole second, runs while the page is
lit and the track plays. The bar has 1,000 steps and is drawn where it changes, once a second. If the
phone's word comes a little later than the last time, the clock does not go back by that one second; a
jump is shown.

| `phone/music.state` | The page |
| --- | --- |
| `DC_MUSIC_NO_PHONE` | Nothing while the phone is there and has not told yet, else "Your phone is not nearby" |
| `DC_MUSIC_NOT_ALLOWED` | "Allow access to music in the Janus app" |
| `DC_MUSIC_NOTHING` | "Nothing is playing" |
| `DC_MUSIC_TRACK` | The player |

Now Playing needs `media` of the connected phone: without it the box has the system's page, which says
[what is missing](phone-features.md) — no phone, one that is not nearby, one whose app is too old — and
the player takes its place as the phone comes. A player that runs is given 10 s for the connection to
come back, and says itself meanwhile that the phone is gone, in the same words.

The watch faces show a small note while the phone plays, one of the
[signs on the face](window-management.md#signs-on-the-face), and a tap on it opens the page as
[a visit](window-management.md#a-visit), left to the face. From the launcher it is a destination like any
other. Nothing opens by itself.

## Verification

The feature is tested with [a phone in memory](../development/testing.md#phone-companion): every state,
texts at and over their limits, commands and their answers, a cover in pieces, one replaced in the
middle, one that is too large, broken or never comes, hours in which nobody looks, and a session
that ends at each point. [`qemu_link_whole_music`](../../tests/scripts/companion_link.py) has a phone
play to JanusOS over Bluetooth.

The surface's position is tested with a clock that the test moves, and its page in `tests/wm` with the
test in the companion's place: what the phone says, refuses and never answers, the pace of the volume,
the dark, covers that are late, broken or replaced while they are read, and what a launch shows before
the player is entered. While the crown turns the volume, at each screen's size, a panel that gets only what
is drawn again has to have the page as it is drawn whole, after each frame (`tests/wm/panel.h`). The page's
widgets and the decoder are tested in `tests/gui`, and `qemu_music`
takes the page's pictures in both languages. On the watch the [step
table](../development/testing.md#step-tables-on-the-watch) `music` plays the phone, and times the covers
and the frames of a title that runs.
